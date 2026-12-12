#include "brick.h"

DefineError(errBuildFailed, "the build failed");
DefineError(errNoToolchain, "no toolchain for the target");

// ~~~~ the command line

static string targetName;
static string modeName = NewStringOf("debug");
static string compilerName;
static string standardName = NewStringOf("c23");
static string sanitizerName = NewStringOf("none");
static bool fallbacks;
static bool allTargets;
static bool verbose;

static error RunBuild(AllocatorRef allocator, stringArrayMC operands);
static error RunTest(AllocatorRef allocator, stringArrayMC operands);
static error RunMatrix(AllocatorRef allocator, stringArrayMC operands);
static error RunTargets(AllocatorRef allocator, stringArrayMC operands);
static error RunClean(AllocatorRef allocator, stringArrayMC operands);

#define commonOptions                                                                                                         \
	NewStringOption('t', "target", &targetName, "what to build for: linux-arm64, windows-amd64, ... (default: this machine)"), \
		NewChoiceOption('m', "mode", &modeName, "debug,release-safe,release-fast,release-small", "how to build"),             \
		NewStringOption('c', "compiler", &compilerName, "a compiler to use instead of the target's usual one: clang, gcc-14"), \
		NewChoiceOption(0, "standard", &standardName, "c23,c2y", "the C standard: C23, or the next one"),                                 \
		NewBoolOption(0, "fallbacks", &fallbacks, "force every fallback cframework has, to test them"),                           \
		NewChoiceOption(0, "sanitize", &sanitizerName, "none,address,thread", "build with a sanitizer"),                     \
		NewBoolOption('v', "verbose", &verbose, "show every command brick runs")

static Option buildOptions[] = {commonOptions};
static Option testOptions[] = {commonOptions, NewBoolOption('a', "all-targets", &allTargets, "test on every target")};

static Command commands[] = {
	NewCommand("build", RunBuild, buildOptions, "build the program in this folder"),
	NewCommand("test", RunTest, testOptions, "build and run this folder's tests"),
	NewCommand("matrix", RunMatrix, NoOptions, "test across modes, compilers and targets: \"local\" (the default) or \"wide\""),
	NewCommand("targets", RunTargets, NoOptions, "list the targets, and the toolchain each would use"),
	NewCommand("clean", RunClean, NoOptions, "remove this folder's output"),
};

error Main() { return commandline.Run(NewArrayOf(Command, commands), runtime.Allocator(), os.Args()); }

static BuildOptions optionsGiven(void) {
	return (BuildOptions){
		.Target = targetName,
		.Mode = BuildModeOf(modeName),
		.Compiler = compilerName,
		.Standard = strings.Equal(standardName, NewStringOf("c23")) ? (string){nil, 0} : standardName,
		.Sanitizer = strings.Equal(sanitizerName, NewStringOf("none")) ? (string){nil, 0} : sanitizerName,
		.Fallbacks = fallbacks,
		.Verbose = verbose,
	};
}

// ~~~~ build

static error RunBuild(AllocatorRef allocator, stringArrayMC operands) {
	if (operands.Length > 0) {
		Complain(NewStringOf("brick build: builds the program in the current folder, and takes no operands\n"));
		return errors.Usage;
	}
	ArenaRef arena = memory.NewArena(allocator);
	if (arena == nil) {
		return errors.OutOfMemory;
	}
	Build build;
	ProjectFiles files;
	error err = PrepareBuild(allocator, memory.ArenaAllocator(arena), optionsGiven(), &build);
	err = err != nil ? err : FindProjectFiles(&build, &files);
	if (err == nil && files.program.Length == 0) {
		Complain(NewStringOf("brick: there are no .c files here to build\n"));
		err = errors.Usage;
	}
	err = err != nil ? err : UseFiles(&build, files.program, files.headers);
	err = err != nil ? err : CompileAndLink(&build);
	memory.DeleteArena(&arena);
	return err;
}

// ~~~~ tests

// one build's tests, its results said as they come
static error testOne(AllocatorRef allocator, AllocatorRef scratch, BuildOptions options, TestParts parts, TestResultListRef results) {
	Build build;
	error err = PrepareBuild(allocator, scratch, options, &build);
	usize before = results->Length;
	if (err == errNoToolchain || err == errors.Usage) {
		StringBuilder label = strings.NewBuilder(scratch, (StringBuilderOptions){});
		strings.AppendFormat(&label, "{} {}", FormatString(options.Target.Length > 0 ? options.Target : NewStringOf("this machine")),
							FormatString(options.Compiler.Length > 0 ? options.Compiler : NewStringOf("")));
		err = append(results, (TestResult){strings.Text(&label), NewStringOf("skip"), NewStringOf("no toolchain")});
	} else if (err == nil) {
		err = RunTests(&build, parts, results);
	}
	for (usize i = before; i < results->Length; i++) {
		TestResult result = results->Data[i];
		StringBuilder line = strings.NewBuilder(scratch, (StringBuilderOptions){});
		strings.AppendFormat(&line, "{}: {} {}\n", FormatString(result.Label), FormatString(result.Outcome), FormatString(result.Detail));
		Say(strings.Text(&line));
	}
	return err;
}

static error RunTest(AllocatorRef allocator, stringArrayMC operands) {
	(void)operands;
	ArenaRef arena = memory.NewArena(allocator);
	if (arena == nil) {
		return errors.OutOfMemory;
	}
	AllocatorRef scratch = memory.ArenaAllocator(arena);
	TestResultList results = TestResultListNew(scratch, (ListOptions){});
	TestParts parts = {true, true, true};
	error err = nil;
	if (allTargets) {
		TargetArrayMC targets = Targets();
		for (usize i = 0; err == nil && i < targets.Length; i++) {
			BuildOptions options = optionsGiven();
			options.Target = targets.Data[i].Name;
			err = testOne(allocator, scratch, options, parts, &results);
		}
	} else {
		err = testOne(allocator, scratch, optionsGiven(), parts, &results);
	}
	Say(NewStringOf("\n"));
	bool passed = ReportResults(scratch, results);
	memory.DeleteArena(&arena);
	return err != nil ? err : passed ? nil : errTestsFailed;
}

// The matrix: what the phase 0 script ran. "local" is the everyday run on this machine; "wide" adds clang and
// every C standard and mode, the must-not-compile tests with both compilers, and every target through zig.
static error RunMatrix(AllocatorRef allocator, stringArrayMC operands) {
	string which = operands.Length > 0 ? operands.Data[0] : NewStringOf("local");
	bool wide = strings.Equal(which, NewStringOf("wide"));
	if (!wide && !strings.Equal(which, NewStringOf("local"))) {
		Complain(NewStringOf("brick matrix: \"local\" or \"wide\"\n"));
		return errors.Usage;
	}
	ArenaRef arena = memory.NewArena(allocator);
	if (arena == nil) {
		return errors.OutOfMemory;
	}
	AllocatorRef scratch = memory.ArenaAllocator(arena);
	TestResultList results = TestResultListNew(scratch, (ListOptions){});
	TestParts unit = {true, false, false};
	TestParts unitAndPrograms = {true, true, false};
	TestParts negative = {false, false, true};
	error err = nil;

	char const* compilers[] = {"gcc", "clang"};
	usize compilerCount = wide ? 2 : 1;
	for (usize c = 0; err == nil && c < compilerCount; c++) {
		string compiler = wide ? (string){compilers[c], strlen(compilers[c])} : (string){nil, 0};
		char const* standards[] = {"", "c2y"};  // C23, and the next standard, which new compilers will move to
		for (usize s = 0; err == nil && s < (wide ? 2u : 1u); s++) {
			BuildMode modes[] = {BuildModeDebug, BuildModeReleaseSafe, BuildModeReleaseFast, BuildModeReleaseSmall};
			for (usize m = 0; err == nil && m < 4; m++) {
				if (!wide && modes[m] != BuildModeDebug && modes[m] != BuildModeReleaseFast) {
					continue;
				}
				BuildOptions options = {.Compiler = compiler, .Standard = {standards[s], strlen(standards[s])}, .Mode = modes[m], .Verbose = verbose};
				err = testOne(allocator, scratch, options, s == 0 ? unitAndPrograms : unit, &results);
			}
			BuildOptions forced = {.Compiler = compiler, .Standard = {standards[s], strlen(standards[s])}, .Fallbacks = true};
			err = err != nil ? err : testOne(allocator, scratch, forced, unit, &results);
		}
		char const* sanitizers[] = {"address", "thread"};
		for (usize s = 0; err == nil && s < 2; s++) {
			BuildOptions options = {.Compiler = compiler, .Sanitizer = {sanitizers[s], strlen(sanitizers[s])}};
			err = testOne(allocator, scratch, options, unit, &results);
		}
		for (usize f = 0; err == nil && f < (wide ? 2u : 1u); f++) {
			BuildOptions options = {.Compiler = compiler, .Fallbacks = f == 1};
			err = testOne(allocator, scratch, options, negative, &results);
		}
	}
	if (wide) {
		TargetArrayMC targets = Targets();
		for (usize i = 0; err == nil && i < targets.Length; i++) {
			BuildMode modes[] = {BuildModeDebug, BuildModeReleaseFast};
			for (usize m = 0; err == nil && m < 2; m++) {
				BuildOptions options = {.Target = targets.Data[i].Name, .Mode = modes[m], .Zig = true};
				err = testOne(allocator, scratch, options, unit, &results);
			}
		}
	}
	Say(NewStringOf("\n"));
	bool passed = ReportResults(scratch, results);
	memory.DeleteArena(&arena);
	return err != nil ? err : passed ? nil : errTestsFailed;
}

// ~~~~ targets and clean

static error RunTargets(AllocatorRef allocator, stringArrayMC operands) {
	(void)operands;
	ArenaRef arena = memory.NewArena(allocator);
	if (arena == nil) {
		return errors.OutOfMemory;
	}
	AllocatorRef scratch = memory.ArenaAllocator(arena);
	TargetArrayMC targets = Targets();
	TargetRefMC host = HostTarget();
	StringBuilder table = strings.NewBuilder(scratch, (StringBuilderOptions){});
	for (usize i = 0; i < targets.Length; i++) {
		Toolchain toolchain;
		error err = FindToolchain(scratch, &targets.Data[i], (string){nil, 0}, false, &toolchain);
		usize start = strings.Text(&table).Length;
		strings.AppendFormat(&table, "{}{}", FormatString(targets.Data[i].Name),
							FormatString(&targets.Data[i] == host ? NewStringOf(" (this machine)") : NewStringOf("")));
		for (usize width = strings.Text(&table).Length - start; width < 34; width++) {
			strings.Append(&table, NewStringOf(" "));
		}
		strings.AppendFormat(&table, "{}\n", FormatString(err == nil ? toolchain.Description : NewStringOf("no toolchain")));
	}
	Say(strings.Text(&table));
	memory.DeleteArena(&arena);
	return nil;
}

static error RunClean(AllocatorRef allocator, stringArrayMC operands) {
	(void)operands;
	string folder;
	error err = os.Getwd(allocator, &folder);
	if (err != nil) {
		return err;
	}
	StringBuilder output = strings.NewBuilder(allocator, (StringBuilderOptions){});
	strings.AppendFormat(&output, "{}/output", FormatString(folder));
	err = os.RemoveAll(strings.Text(&output));
	strings.DeleteBuilder(&output);
	strings.Delete(allocator, &folder);
	return err;
}
