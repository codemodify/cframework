#include "brick.h"

#include <cframework/chrono>
#include <cframework/concurrency/atomic>
#include <cframework/concurrency/channels>
#include <cframework/concurrency/workers>
#include <cframework/exec>
#include <cframework/os>
#include <cframework/path/filepath>
#include <cframework/strconv>
#include <cframework/strings>

// `brick test` for one build: the unit tests linked together with the testing block, which stands in for the
// runtime; each program test built on its own with the real runtime and run as its comments say; each
// must-not-compile test compiled twice, once with its offending line switched off (which must compile) and once
// as it is (which must not).
//
// A test runs in three steps: everything is built, every program is run on the target, the results are judged.
// Programs run natively, under qemu (the kernel's binfmt hands foreign Linux programs to it), in brick's Windows VM
// (all of them in one boot: see vm.c), or not at all, when nothing here can run programs for the target.
//
// A program test states what it must do at its top:
//
//		// arguments: one "two words"
//		// expect exit: 1							// expect exit (checks on): 134
//		// expect stderr: error: timeout			// expect stdout (debug): leak: 8 bytes
//
// Several runs of one program: each `// case: <arguments>` starts one, and the expect lines after it belong to it;
// expect lines before the first case apply to every case. "checks on" is Debug and ReleaseSafe, "checks off"
// ReleaseFast and ReleaseSmall; "unix" and "windows" are the target's family; "sanitized" and "unsanitized" say
// whether a sanitizer watches, which catches a crash and exits its own way.

DefineError(errTestsFailed, "tests failed");

static Duration const unitLimit = 5 * chrono.Minute;
static Duration const programLimit = 1 * chrono.Minute;

static error addResult(BuildRefMC build, TestResultListRef results, char const* part, char const* outcome, string detail) {
	StringBuilder label = strings.NewBuilder(build->memory, (StringBuilderOptions){});
	strings.AppendFormat(&label, "{}{}{}", FormatString(build->variant), FormatString(part[0] != 0 ? NewStringOf(" ") : NewStringOf("")),
						FormatString((string){part, strlen(part)}));
	return append(results, (TestResult){strings.Text(&label), (string){outcome, strlen(outcome)}, detail});
}

static string lastLine(string text) {
	text = strings.TrimSpace(text);
	usize start = text.Length;
	while (start > 0 && text.Data[start - 1] != '\n') {
		start--;
	}
	return strings.TrimSpace(part(text, start, text.Length));
}

// ~~~~ running programs on the target

static void runHere(BuildRefMC build, TestRunRef run) {
	stringList command = stringListNew(build->memory, (ListOptions){});
	stringList environment = stringListNew(build->memory, (ListOptions){});
	error err = append(&command, run->Binary);
	for (usize i = 0; err == nil && i < run->Arguments.Length; i++) {
		err = append(&command, run->Arguments.Data[i]);
	}
	if (err == nil && strings.Equal(build->options.Sanitizer, NewStringOf("address"))) {
		err = append(&environment, NewStringOf("ASAN_OPTIONS=detect_leaks=0"));	 // tests panic halfway on purpose
	}
	if (err == nil && strings.Equal(build->target->Runner, NewStringOf("qemu"))) {
		// qemu's user mode passes most system calls on, not all; a test can tell an emulator's gap from a fault
		err = append(&environment, NewStringOf("BRICK_EMULATOR=qemu"));
	}
	ProcessRef process = nil;
	ProcessOptions options = {.Arguments = {command.Data, command.Length}, .Environment = {environment.Data, environment.Length},
							  .Dir = build->output, .Output = exec.OutputCaptureSeparately};
	err = err != nil ? err : exec.New(build->memory, &process, options);
	ProcessResult result = {};
	if (err == nil) {
		err = exec.WaitTimeout(process, run->Limit, &result);
		if (err == errors.Timeout) {
			run->TimedOut = true;
			exec.Stop(process);
			err = exec.Wait(process, &result);
		}
		exec.Delete(&process);
	}
	run->Err = err;
	run->Ran = err == nil;
	run->ExitCode = result.ExitCode;
	run->Output = result.Output;  // the build's arena's: nothing to give back
	run->ErrorOutput = result.ErrorOutput;
}

error RunOnTarget(BuildRefMC build, TestRunList runs) {
	string runner = build->target->Runner;
	if (strings.Equal(runner, NewStringOf("link")) || runs.Length == 0) {
		return nil;
	}
	if (strings.Equal(runner, NewStringOf("windows-vm"))) {
		return RunInWindowsVm(build, runs);
	}
	for (usize i = 0; i < runs.Length; i++) {
		runHere(build, &runs.Data[i]);
	}
	return nil;
}

// ~~~~ unit tests

// builds the unit tests and queues their run; false in `built` when they did not build
static error buildUnitTests(BuildRef build, ProjectFilesRef files, TestRunListRef runs, boolRef built) {
	*built = false;
	stringList all = stringListNew(build->memory, (ListOptions){});
	error err = nil;
	for (usize i = 0; err == nil && i < files->program.Length; i++) {
		err = append(&all, files->program.Data[i]);
	}
	for (usize i = 0; err == nil && i < files->unitTests.Length; i++) {
		err = append(&all, files->unitTests.Data[i]);
	}
	err = err != nil ? err : UseFiles(build, all, files->headers);
	if (err != nil) {
		return err;
	}
	string program = build->program;
	StringBuilder name = strings.NewBuilder(build->memory, (StringBuilderOptions){});
	strings.AppendFormat(&name, "{}-tests", FormatString(program));
	build->program = strings.Text(&name);
	err = CompileAndLink(build);
	TestRun run = {.Name = build->program, .Binary = ProgramPath(build, build->program),
				   .Arguments = stringListNew(build->memory, (ListOptions){}), .Limit = unitLimit};
	build->program = program;
	if (err == errBuildFailed) {
		return nil;
	}
	*built = err == nil;
	return err != nil ? err : append(runs, run);
}

static error judgeUnitTests(BuildRefMC build, bool built, TestRunRef run, TestResultListRef results) {
	if (!built) {
		return addResult(build, results, "", "error", NewStringOf("the tests did not build"));
	}
	if (run->Err != nil) {
		StringBuilder detail = strings.NewBuilder(build->memory, (StringBuilderOptions){});
		strings.AppendFormat(&detail, "could not run: {}", FormatError(run->Err));
		return addResult(build, results, "", "error", strings.Text(&detail));
	}
	if (!run->Ran) {
		return addResult(build, results, "", "built", NewStringOf("linked only; nothing here can run it"));
	}
	if (run->ExitCode == 0 && !run->TimedOut) {
		return addResult(build, results, "", "pass", lastLine(run->Output));
	}
	Complain(run->Output);
	Complain(run->ErrorOutput);
	StringBuilder detail = strings.NewBuilder(build->memory, (StringBuilderOptions){});
	strings.AppendFormat(&detail, "{}exit {}: {}", FormatString(run->TimedOut ? NewStringOf("too slow, stopped; ") : NewStringOf("")),
						FormatInt(run->ExitCode), FormatString(lastLine(run->Output)));
	return addResult(build, results, "", "fail", strings.Text(&detail));
}

// ~~~~ program tests

typedef struct {
	usize run;	// 0: every run
	string kind;
	string qualifier;
	string value;
} Expectation;
DefineArray(Expectation);

typedef struct {
	string name;
	stringList runs;  // each run's arguments, as written
	ExpectationList expectations;
	bool built;
	usize firstRun;	 // its first run in the list of every run
} ProgramTest;
DefineArray(ProgramTest);

static error readProgramTest(BuildRefMC build, string path, ProgramTest* test) {
	test->runs = stringListNew(build->memory, (ListOptions){});
	test->expectations = ExpectationListNew(build->memory, (ListOptions){});
	byteArray contents;
	error err = os.ReadFile(build->memory, path, &contents);
	string rest = StringOfBytes(contents);
	string line;
	string arguments = {nil, 0};
	bool cases = false;
	for (bool more = err == nil; err == nil && more;) {
		more = strings.Cut(rest, '\n', &line, &rest);
		if (strings.HasPrefix(line, NewStringOf("// case:"))) {
			cases = true;
			err = append(&test->runs, strings.TrimSpace(part(line, 8, line.Length)));
		} else if (strings.HasPrefix(line, NewStringOf("// arguments:"))) {
			arguments = strings.TrimSpace(part(line, 13, line.Length));
		} else if (strings.HasPrefix(line, NewStringOf("// expect "))) {
			string spec = part(line, 10, line.Length);
			string head;
			string value;
			strings.Cut(spec, ':', &head, &value);
			string kind = strings.TrimSpace(head);
			string qualifier = {nil, 0};
			isize open = strings.Index(kind, NewStringOf(" ("));
			if (open >= 0 && strings.HasSuffix(kind, NewStringOf(")"))) {
				qualifier = part(kind, (usize)open + 2, kind.Length - 1);
				kind = part(kind, 0, (usize)open);
			}
			if (value.Length > 0 && value.Data[0] == ' ') {
				value = part(value, 1, value.Length);
			}
			err = append(&test->expectations, (Expectation){test->runs.Length, kind, qualifier, strings.TrimSpace(value)});
		}
	}
	if (err == nil && !cases) {
		err = append(&test->runs, arguments);
	}
	return err;
}

// words, with double quotes around a word that holds spaces
static stringList splitArguments(BuildRefMC build, string text) {
	stringList words = stringListNew(build->memory, (ListOptions){});
	usize at = 0;
	while (at < text.Length) {
		while (at < text.Length && text.Data[at] == ' ') {
			at++;
		}
		if (at == text.Length) {
			break;
		}
		usize start = at;
		char end = ' ';
		if (text.Data[at] == '"') {
			end = '"';
			start = ++at;
		}
		while (at < text.Length && text.Data[at] != end) {
			at++;
		}
		(void)!append(&words, part(text, start, at));
		if (at < text.Length) {
			at++;
		}
	}
	return words;
}

// every qualifier, separated by commas, must hold: "(debug, windows)"
static bool applies(BuildRefMC build, Expectation expectation, usize run) {
	if (expectation.run != 0 && expectation.run != run) {
		return false;
	}
	bool checks = build->mode == BuildModeDebug || build->mode == BuildModeReleaseSafe;
	bool unix = TargetIsUnix(build->target);
	bool sanitized = build->options.Sanitizer.Length > 0;
	string rest = expectation.qualifier;
	string qualifier;
	for (bool more = rest.Length > 0; more;) {
		more = strings.Cut(rest, ',', &qualifier, &rest);
		qualifier = strings.TrimSpace(qualifier);
		bool holds = (strings.Equal(qualifier, NewStringOf("debug")) && build->mode == BuildModeDebug) ||
					 (strings.Equal(qualifier, NewStringOf("checks on")) && checks) || (strings.Equal(qualifier, NewStringOf("checks off")) && !checks) ||
					 (strings.Equal(qualifier, NewStringOf("unix")) && unix) || (strings.Equal(qualifier, NewStringOf("windows")) && !unix) ||
					 (strings.Equal(qualifier, NewStringOf("sanitized")) && sanitized) ||
					 (strings.Equal(qualifier, NewStringOf("unsanitized")) && !sanitized);
		if (!holds) {
			return false;
		}
	}
	return true;
}

// builds every program test, reads what each states, and queues its runs
static error buildProgramTests(BuildRef build, ProjectFilesRef files, ProgramTestListRef tests, TestRunListRef runs) {
	string program = build->program;
	string output = build->output;
	build->output = filepath.Join(build->memory, output, NewStringOf("program-tests"));
	error err = nil;
	for (usize f = 0; err == nil && f < files->programTests.Length; f++) {
		string path = files->programTests.Data[f];
		ProgramTest test = {};
		test.name = filepath.Base(path);
		test.name = part(test.name, 0, test.name.Length - 2);	 // without ".c"
		stringList one = stringListNew(build->memory, (ListOptions){});
		err = append(&one, path);
		err = err != nil ? err : UseFiles(build, one, files->headers);
		build->program = test.name;
		error built = err != nil ? err : CompileAndLink(build);
		test.built = built == nil;
		err = built == errBuildFailed ? nil : built;
		err = err != nil ? err : readProgramTest(build, path, &test);
		test.firstRun = runs->Length;
		for (usize r = 0; err == nil && test.built && r < test.runs.Length; r++) {
			TestRun run = {.Name = test.name, .Binary = ProgramPath(build, test.name), .Arguments = splitArguments(build, test.runs.Data[r]),
						   .Limit = programLimit};
			err = append(runs, run);
		}
		err = err != nil ? err : append(tests, test);
	}
	build->program = program;
	build->output = output;
	return err;
}

static error judgeProgramTests(BuildRefMC build, ProgramTestList tests, TestRunList runs, TestResultListRef results) {
	usize passed = 0;
	usize failed = 0;
	usize unrunnable = 0;
	StringBuilder wrong = strings.NewBuilder(build->memory, (StringBuilderOptions){});
	for (usize t = 0; t < tests.Length; t++) {
		ProgramTest test = tests.Data[t];
		if (!test.built) {
			failed++;
			strings.AppendFormat(&wrong, " {}(build)", FormatString(test.name));
			continue;
		}
		bool every = test.runs.Length == 1 && test.expectations.Length > 0 && test.expectations.Data[0].run == 0;
		for (usize r = 0; r < test.runs.Length; r++) {
			TestRun run = runs.Data[test.firstRun + r];
			usize number = every ? 0 : r + 1;
			if (run.Err != nil || !run.Ran) {
				failed += run.Err != nil;
				unrunnable += run.Err == nil;
				if (run.Err != nil) {
					strings.AppendFormat(&wrong, " {}#{}({})", FormatString(test.name), FormatUint(number), FormatError(run.Err));
				}
				continue;
			}
			int64 expected = 0;
			StringBuilder mistakes = strings.NewBuilder(build->memory, (StringBuilderOptions){});
			for (usize e = 0; e < test.expectations.Length; e++) {
				Expectation expectation = test.expectations.Data[e];
				if (!applies(build, expectation, number == 0 ? 0 : r + 1)) {
					continue;
				}
				if (strings.Equal(expectation.kind, NewStringOf("exit"))) {
					(void)!strconv.ParseInt(expectation.value, &expected);
				} else if (strings.Equal(expectation.kind, NewStringOf("stdout")) && !strings.Contains(run.Output, expectation.value)) {
					strings.Append(&mistakes, NewStringOf(" stdout"));
				} else if (strings.Equal(expectation.kind, NewStringOf("stderr")) && !strings.Contains(run.ErrorOutput, expectation.value)) {
					strings.Append(&mistakes, NewStringOf(" stderr"));
				}
			}
			if (run.ExitCode != expected || run.TimedOut) {
				strings.AppendFormat(&mistakes, " exit={}", FormatInt(run.ExitCode));
			}
			string said = strings.Text(&mistakes);
			if (said.Length == 0) {
				passed++;
			} else {
				failed++;
				strings.AppendFormat(&wrong, " {}#{}({})", FormatString(test.name), FormatUint(number), FormatString(strings.TrimSpace(said)));
			}
		}
	}
	if (unrunnable > 0 && passed == 0 && failed == 0) {
		return addResult(build, results, "programs", "built", NewStringOf("linked only; nothing here can run them"));
	}
	StringBuilder detail = strings.NewBuilder(build->memory, (StringBuilderOptions){});
	if (failed == 0) {
		strings.AppendFormat(&detail, "{} runs did what they state", FormatUint(passed));
		return addResult(build, results, "programs", "pass", strings.Text(&detail));
	}
	strings.AppendFormat(&detail, "{} wrong:{}", FormatUint(failed), FormatString(strings.Text(&wrong)));
	return addResult(build, results, "programs", "fail", strings.Text(&detail));
}

// ~~~~ must-not-compile tests: compiled in parallel, never cached

typedef struct {
	BuildRefMC build;
	string source;
	bool controlBuilt;	// with its offending line switched off: must be true
	bool refused;		// as it is: must be true
	error err;
} NegativeJob;
DefineRef(NegativeJob);
DefineChannel(NegativeJob);
DefineArray(NegativeJob);

static AtomicUint32 negativeNumber;

static error compileOnly(NegativeJobRef job, bool control, boolRef compiled) {
	BuildRefMC build = job->build;
	AllocatorRef allocator = build->shared;
	StringBuilder object = strings.NewBuilder(allocator, (StringBuilderOptions){});
	strings.AppendFormat(&object, "{}/temporary/negative-{}-{}.o", FormatString(build->cache), FormatInt(chrono.Now().nanoseconds),
						FormatUint(atomic.AddUint32(&negativeNumber, 1)));
	stringList command = stringListNew(allocator, (ListOptions){});
	error err = strings.Full(&object) ? errors.OutOfMemory : nil;
	for (usize i = 0; err == nil && i < build->toolchain.Command.Length; i++) {
		err = append(&command, build->toolchain.Command.Data[i]);
	}
	for (usize i = 0; err == nil && i < build->flags.Length; i++) {
		err = append(&command, build->flags.Data[i]);
	}
	if (err == nil && control) {
		err = append(&command, NewStringOf("-Dcframework_negative_control"));
	}
	string const tail[] = {NewStringOf("-c"), job->source, NewStringOf("-o"), strings.Text(&object)};
	for (usize i = 0; err == nil && i < 4; i++) {
		err = append(&command, tail[i]);
	}
	ProcessResult result;
	if (err == nil) {
		err = exec.Run(allocator, (ProcessOptions){.Arguments = {command.Data, command.Length}, .Output = exec.OutputDiscard}, &result);
	}
	*compiled = err == nil && result.ExitCode == 0;
	(void)!os.Remove(strings.Text(&object));
	stringListDelete(&command);
	strings.DeleteBuilder(&object);
	return err;
}

static void negativeJob(pointer context) {
	NegativeJobRef job = context;
	bool compiled;
	job->err = compileOnly(job, true, &job->controlBuilt);
	if (job->err == nil) {
		job->err = compileOnly(job, false, &compiled);
		job->refused = !compiled;
	}
}

static error negativeTests(BuildRef build, ProjectFilesRef files, TestResultListRef results) {
	NegativeJobArray jobs = NegativeJobArrayNew(build->memory, files->negativeTests.Length);
	WorkerPoolRef pool = workers.New(build->shared, (WorkerPoolOptions){.Name = NewStringOf("negative")});
	ChannelRef finished = NegativeJobChannelNew(build->shared, jobs.Length);
	error err = jobs.Length == files->negativeTests.Length && pool != nil && finished != nil ? nil : errors.OutOfMemory;
	usize queued = 0;
	for (usize i = 0; err == nil && i < jobs.Length; i++) {
		jobs.Data[i] = (NegativeJob){build, files->negativeTests.Data[i], false, false, nil};
		NegativeJobRef job = &jobs.Data[i];
		err = NegativeJobChannelRunOn(pool, negativeJob, &job, finished);
		queued += err == nil;
	}
	usize passed = 0;
	StringBuilder wrong = strings.NewBuilder(build->memory, (StringBuilderOptions){});
	for (usize i = 0; i < queued; i++) {
		NegativeJobRef job;
		if (NegativeJobChannelReceive(finished, &job) != nil) {
			break;
		}
		if (job->err == nil && job->controlBuilt && job->refused) {
			passed++;
		} else {
			strings.AppendFormat(&wrong, " {}({})", FormatString(filepath.Base(job->source)),
								FormatString(job->err != nil ? NewStringOf("error") : !job->controlBuilt ? NewStringOf("control did not build")
																									  : NewStringOf("compiled")));
		}
	}
	workers.Delete(&pool);
	channels.Delete(&finished);
	if (err != nil) {
		return err;
	}
	StringBuilder detail = strings.NewBuilder(build->memory, (StringBuilderOptions){});
	if (passed == queued) {
		strings.AppendFormat(&detail, "{} refused as they should be", FormatUint(passed));
		return addResult(build, results, "must-not-compile", "pass", strings.Text(&detail));
	}
	strings.AppendFormat(&detail, "{} wrong:{}", FormatUint(queued - passed), FormatString(strings.Text(&wrong)));
	return addResult(build, results, "must-not-compile", "fail", strings.Text(&detail));
}

// ~~~~

// builds everything, runs every program on the target in one go (one boot of the Windows VM), then judges
error RunTests(BuildRef build, TestParts parts, TestResultListRef results) {
	build->options.Quiet = true;
	ProjectFiles files;
	error err = FindProjectFiles(build, &files);
	TestRunList runs = TestRunListNew(build->memory, (ListOptions){});
	ProgramTestList tests = ProgramTestListNew(build->memory, (ListOptions){});
	bool unit = err == nil && parts.Unit && files.unitTests.Length > 0;
	bool programs = err == nil && parts.Programs && files.programTests.Length > 0;
	bool unitBuilt = false;
	if (unit) {
		err = buildUnitTests(build, &files, &runs, &unitBuilt);
	}
	if (err == nil && programs) {
		err = buildProgramTests(build, &files, &tests, &runs);
	}
	err = err != nil ? err : RunOnTarget(build, runs);
	if (err == nil && unit) {
		err = judgeUnitTests(build, unitBuilt, unitBuilt ? &runs.Data[0] : nil, results);
	}
	if (err == nil && programs) {
		err = judgeProgramTests(build, tests, runs, results);
	}
	if (err == nil && parts.Negative && files.negativeTests.Length > 0) {
		err = negativeTests(build, &files, results);
	}
	return err;
}

bool ReportResults(AllocatorRef memory, TestResultList results) {
	usize failures = 0;
	StringBuilder table = strings.NewBuilder(memory, (StringBuilderOptions){});
	for (usize i = 0; i < results.Length; i++) {
		TestResult result = results.Data[i];
		strings.Append(&table, result.Label);
		for (usize width = result.Label.Length; width < 56; width++) {
			strings.Append(&table, NewStringOf(" "));
		}
		strings.Append(&table, NewStringOf(" "));	// even after a label longer than the column
		strings.Append(&table, result.Outcome);
		for (usize width = result.Outcome.Length; width < 8; width++) {
			strings.Append(&table, NewStringOf(" "));
		}
		strings.AppendFormat(&table, " {}\n", FormatString(result.Detail));
		failures += strings.Equal(result.Outcome, NewStringOf("fail")) || strings.Equal(result.Outcome, NewStringOf("error"));
	}
	if (failures == 0) {
		strings.AppendFormat(&table, "\nall {} passed\n", FormatUint(results.Length));
	} else {
		strings.AppendFormat(&table, "\n{} of {} failed\n", FormatUint(failures), FormatUint(results.Length));
	}
	Say(strings.Text(&table));
	return failures == 0;
}
