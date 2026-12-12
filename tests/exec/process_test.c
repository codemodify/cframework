#include <cframework/testing>

#include <cframework/chrono>
#include <cframework/concurrency/threads>
#include <cframework/exec>
#include <cframework/memory>
#include <cframework/os>
#include <cframework/path/filepath>
#include <cframework/strings>

#include <signal.h>
#include <stdio.h>
#include <stdlib.h>

// The programs the tests start are shell commands: `/bin/sh -c '<script>'` on unix, `cmd.exe /d /c <script>` on
// Windows, each with scripts in its own language.

typedef struct {
	string words[4];
} Shell;

static stringArrayMC ShellArguments(Shell* shell, char const* script) {
#if defined(cframework_os_windows)
	shell->words[0] = NewStringOf("cmd.exe");
	shell->words[1] = NewStringOf("/d");
	shell->words[2] = NewStringOf("/c");
	shell->words[3] = (string){script, strlen(script)};
	return stringArrayView(NewArrayOf(string, shell->words));
#else
	shell->words[0] = NewStringOf("/bin/sh");
	shell->words[1] = NewStringOf("-c");
	shell->words[2] = (string){script, strlen(script)};
	return (stringArrayMC){shell->words, 3};
#endif
}

static ProcessOptions Capturing(Shell* shell, char const* script) {
	return (ProcessOptions){.Arguments = ShellArguments(shell, script), .Output = exec.OutputCapture};
}

static bool Is(string actual, char const* expected) { return strings.Equal(actual, (string){expected, strlen(expected)}); }

// ~~~~ on every OS

Test(cframework/exec, ZeroBytesCannotBePassedOn) {
	Shell shell;
	ProcessOptions options = {.Arguments = ShellArguments(&shell, "exit 0")};
	string words[] = {options.Arguments.Data[0], NewStringOf("-c"), NewStringOf("exit 0\0rm -rf /")};
	ProcessRef process;
	Check(exec.New(memory.System(), &process, (ProcessOptions){.Arguments = stringArrayView(NewArrayOf(string, words))}) == errors.NotSupported);
	Check(process == nil);
}

Test(cframework/exec, MissingProgramsAreNotFound) {
	string path;
	Check(exec.LookPath(memory.System(), NewStringOf("cframework-no-such-program"), &path) == errors.NotFound);
	Check(path.Length == 0);
	string missing[] = {NewStringOf("cframework-no-such-program")};
	ProcessRef process = (ProcessRef)1;
	Check(exec.New(memory.System(), &process, (ProcessOptions){.Arguments = stringArrayView(NewArrayOf(string, missing))}) == errors.NotFound);
	Check(process == nil);
}

#if defined(cframework_os_unix)

// ~~~~ running and results

Test(cframework/exec, RunProcessGivesTheExitCodeAndTheOutputInOrder) {
	Shell shell;
	ProcessResult result;
	Check(exec.Run(memory.System(), Capturing(&shell, "echo out; echo err >&2; echo again; exit 3"), &result) == nil);
	Check(result.ExitCode == 3);
	Check(result.Signal == 0);
	Check(Is(result.Output, "out\nerr\nagain\n"));
	strings.Delete(memory.System(), &result.Output);
}

Test(cframework/exec, NothingCapturedIsAnEmptyOutput) {
	Shell shell;
	ProcessResult result;
	Check(exec.Run(memory.System(), Capturing(&shell, "exit 0"), &result) == nil);
	Check(result.ExitCode == 0);
	Check(result.Output.Data == nil && result.Output.Length == 0);

	ProcessOptions discarding = {.Arguments = ShellArguments(&shell, "echo lost; echo lost >&2"), .Output = exec.OutputDiscard};
	Check(exec.Run(memory.System(), discarding, &result) == nil);
	Check(result.ExitCode == 0 && result.Output.Length == 0);

	ProcessOptions inheriting = {.Arguments = ShellArguments(&shell, "exit 7")};
	Check(exec.Run(memory.System(), inheriting, &result) == nil);
	Check(result.ExitCode == 7 && result.Output.Length == 0);
}

Test(cframework/exec, InputIsAlwaysEmpty) {
	Shell shell;
	ProcessResult result;
	Check(exec.Run(memory.System(), Capturing(&shell, "cat; echo done"), &result) == nil);	// cat ends at once
	Check(Is(result.Output, "done\n"));
	strings.Delete(memory.System(), &result.Output);
}

Test(cframework/exec, ASignalSaysHowItEnded) {
	Shell shell;
	ProcessResult result;
	Check(exec.Run(memory.System(), Capturing(&shell, "kill -TERM $$"), &result) == nil);
	Check(result.Signal == SIGTERM);
	Check(result.ExitCode == 128 + SIGTERM);
}

Test(cframework/exec, ProgramsAreFoundThroughPath) {
	string words[] = {NewStringOf("sh"), NewStringOf("-c"), NewStringOf("exit 4")};
	ProcessResult result;
	Check(exec.Run(memory.System(), (ProcessOptions){.Arguments = stringArrayView(NewArrayOf(string, words))}, &result) == nil);
	Check(result.ExitCode == 4);

	string path;
	Check(exec.LookPath(memory.System(), NewStringOf("sh"), &path) == nil);
	Check(filepath.IsAbs(path));
	Check(Is(filepath.Base(path), "sh"));
	strings.Delete(memory.System(), &path);
	Check(exec.LookPath(memory.System(), NewStringOf("/bin/sh"), &path) == nil);
	Check(Is(path, "/bin/sh"));
	strings.Delete(memory.System(), &path);

	Check(exec.LookPath(memory.System(), NewStringOf("cframework-no-such-program"), &path) == errors.NotFound);
	Check(path.Length == 0);
	string missing[] = {NewStringOf("cframework-no-such-program")};
	ProcessRef process = (ProcessRef)1;
	Check(exec.New(memory.System(), &process, (ProcessOptions){.Arguments = stringArrayView(NewArrayOf(string, missing))}) == errors.NotFound);
	Check(process == nil);
	string absent[] = {NewStringOf("/cframework/no/such/program")};
	Check(exec.New(memory.System(), &process, (ProcessOptions){.Arguments = stringArrayView(NewArrayOf(string, absent))}) == errors.NotFound);
}

Test(cframework/exec, AFileThatCannotRunIsRefused) {
	string folder = testing.TempDir();
	char file[600];
	snprintf(file, sizeof(file), "%.*s/not-a-program", (int)folder.Length, folder.Data);
	string name = {file, strlen(file)};
	Check(os.WriteFileString(name, NewStringOf("#!/bin/sh\n"), (FileOptions){}) == nil);  // 0644: not runnable
	string words[] = {name};
	ProcessRef process;
	Check(exec.New(memory.System(), &process, (ProcessOptions){.Arguments = stringArrayView(NewArrayOf(string, words))}) == errors.PermissionDenied);
	string path;
	Check(exec.LookPath(memory.System(), name, &path) == errors.PermissionDenied);
}

Test(cframework/exec, TheFolderAndTheEnvironmentAreTheChildsOwn) {
	Shell shell;
	ProcessOptions options = Capturing(&shell, "pwd");
	options.Dir = NewStringOf("/");
	ProcessResult result;
	Check(exec.Run(memory.System(), options, &result) == nil);
	Check(Is(result.Output, "/\n"));
	strings.Delete(memory.System(), &result.Output);

	options.Dir = NewStringOf("/cframework/no/such/folder");
	Check(exec.Run(memory.System(), options, &result) == errors.NotFound);

	string entries[] = {NewStringOf("CFRAMEWORK_TEST=one two"), NewStringOf("HOME=/nowhere")};
	options = Capturing(&shell, "echo \"$CFRAMEWORK_TEST|$HOME|${PATH:+inherited}\"");
	options.Environment = stringArrayView(NewArrayOf(string, entries));
	Check(exec.Run(memory.System(), options, &result) == nil);
	Check(Is(result.Output, "one two|/nowhere|inherited\n"));
	strings.Delete(memory.System(), &result.Output);
}

// ~~~~ output

Test(cframework/exec, LargeOutputDoesNotBlockTheProgram) {
	Shell shell;
	ProcessResult result;
	Check(exec.Run(memory.System(), Capturing(&shell, "head -c 1000000 /dev/zero"), &result) == nil);	 // > a pipe
	Check(result.ExitCode == 0);
	Check(result.Output.Length == 1000000);
	strings.Delete(memory.System(), &result.Output);
}

Test(cframework/exec, OutputBeyondTheLimitIsDropped) {
	Shell shell;
	ProcessOptions options = Capturing(&shell, "i=0; while [ $i -lt 3000 ]; do echo 0123456789; i=$((i+1)); done; echo end >&2");
	options.OutputLimit = 1000;
	ProcessResult result;
	Check(exec.Run(memory.System(), options, &result) == nil);
	Check(result.ExitCode == 0);  // it was never left blocked writing
	Check(result.Output.Length == 1000);
	Check(result.Output.Length >= 11 && memcmp(result.Output.Data, "0123456789\n", 11) == 0);
	strings.Delete(memory.System(), &result.Output);
}

Test(cframework/exec, AProgramLeftHoldingTheOutputDoesNotHoldUpTheWait) {
	Shell shell;
	Instant started = chrono.Now();
	ProcessResult result;
	Check(exec.Run(memory.System(), Capturing(&shell, "sleep 3 & echo started"), &result) == nil);
	Check(chrono.Since(started) < 2 * chrono.Second);	// not the 3 seconds the background sleep holds the pipe
	Check(Is(result.Output, "started\n"));
	strings.Delete(memory.System(), &result.Output);
}

Test(cframework/exec, OnlyTheFirstWaitGetsTheOutput) {
	Shell shell;
	ProcessRef process;
	Check(exec.New(memory.System(), &process, Capturing(&shell, "echo once; exit 5")) == nil);
	ProcessResult first;
	ProcessResult second;
	Check(exec.Wait(process, &first) == nil);
	Check(exec.Wait(process, &second) == nil);
	Check(first.ExitCode == 5 && second.ExitCode == 5);
	Check(Is(first.Output, "once\n"));
	Check(second.Output.Length == 0);
	strings.Delete(memory.System(), &first.Output);
	exec.Delete(&process);
	Check(process == nil);
	exec.Delete(&process);  // deleting nil does nothing
}

// ~~~~ waiting with a limit, and stopping

Test(cframework/exec, AWaitCanTimeOutAndAStopEndsTheProcess) {
	Shell shell;
	ProcessRef process;
	Check(exec.New(memory.System(), &process, Capturing(&shell, "echo begun; sleep 10")) == nil);
	ProcessResult result;
	Instant started = chrono.Now();
	Check(exec.WaitTimeout(process, 100 * chrono.Millisecond, &result) == errors.Timeout);
	Check(chrono.Since(started) >= 100 * chrono.Millisecond);
	Check(exec.WaitTimeout(process, 0, &result) == errors.Timeout);
	exec.Stop(process);
	Check(exec.WaitTimeout(process, 5 * chrono.Second, &result) == nil);
	Check(chrono.Since(started) < 5 * chrono.Second);
	Check(result.Signal == SIGKILL);
	Check(Is(result.Output, "begun\n"));  // what came before the timeouts is kept
	strings.Delete(memory.System(), &result.Output);
	exec.Stop(process);  // ended already: nothing happens
	exec.Delete(&process);
}

Test(cframework/exec, ATimedWaitWithoutCapturedOutputSeesTheEnd) {
	Shell shell;
	ProcessRef process;
	Check(exec.New(memory.System(), &process, (ProcessOptions){.Arguments = ShellArguments(&shell, "sleep 0.2; exit 9")}) == nil);
	ProcessResult result;
	Check(exec.WaitTimeout(process, 0, &result) == errors.Timeout);
	Check(exec.WaitTimeout(process, 5 * chrono.Second, &result) == nil);
	Check(result.ExitCode == 9);
	exec.Delete(&process);
}

Test(cframework/exec, DeletingARunningProcessStopsIt) {
	Shell shell;
	ProcessRef process;
	Check(exec.New(memory.System(), &process, Capturing(&shell, "sleep 10")) == nil);
	Instant started = chrono.Now();
	exec.Delete(&process);
	Check(chrono.Since(started) < 5 * chrono.Second);
}

typedef struct {
	ProcessRef process;
	ProcessResult result;
	error err;
} Waiting;
DefineRef(Waiting);

static error WaitForIt(pointer context) {
	WaitingRef waiting = context;
	waiting->err = exec.Wait(waiting->process, &waiting->result);
	return nil;
}

Test(cframework/exec, AnotherThreadCanStopAProcessThatIsWaitedFor) {
	Shell shell;
	Waiting waiting = {};
	Check(exec.New(memory.System(), &waiting.process, (ProcessOptions){.Arguments = ShellArguments(&shell, "sleep 10")}) == nil);
	ThreadRef waiter = threads.New(memory.System(), WaitForIt, &waiting, (ThreadOptions){});
	chrono.Sleep(50 * chrono.Millisecond);
	exec.Stop(waiting.process);
	Check(threads.Wait(waiter) == nil);
	threads.Delete(&waiter);
	Check(waiting.err == nil);
	Check(waiting.result.Signal == SIGKILL);
	exec.Delete(&waiting.process);
}

// ~~~~ memory, arenas, threads

Test(cframework/exec, AnArenaStopsItsProcesses) {
	Shell shell;
	MemoryCheckRef check = memory.NewCheck(memory.System());
	ArenaRef arena = memory.NewArena(memory.CheckAllocator(check));
	ProcessRef process;
	Check(exec.New(memory.ArenaAllocator(arena), &process, Capturing(&shell, "sleep 10")) == nil);
	Instant started = chrono.Now();
	memory.DeleteArena(&arena);
	Check(chrono.Since(started) < 5 * chrono.Second);
	Check(memory.CheckReport(check) == 0);
	memory.DeleteCheck(&check);
}

Test(cframework/exec, RunningOutOfMemoryLeavesNothingBehind) {
	Shell shell;
	MemoryCheckRef check = memory.NewCheck(memory.System());
	usize failures = 0;
	for (usize failing = 1; failing <= 8; failing++) {
		memory.CheckFailAllocation(check, failing);
		ProcessResult result;
		error err = exec.Run(memory.CheckAllocator(check), Capturing(&shell, "echo memory"), &result);
		if (err == nil) {
			Check(Is(result.Output, "memory\n"));
		} else {
			Check(err == errors.OutOfMemory);
			failures++;
		}
		strings.Delete(memory.CheckAllocator(check), &result.Output);
	}
	Check(failures >= 2);
	Check(memory.CheckReport(check) == 0);
	memory.DeleteCheck(&check);
}

enum { jobs = 8, runsPerJob = 10 };

typedef struct {
	int32 number;
	int32 wrong;
} Job;
DefineRef(Job);

static error RunJobs(pointer context) {
	JobRef job = context;
	for (int32 run = 0; run < runsPerJob; run++) {
		char script[64];
		snprintf(script, sizeof(script), "echo %d-%d", (int)job->number, (int)run);
		Shell shell;
		ProcessResult result;
		if (exec.Run(memory.System(), Capturing(&shell, script), &result) != nil) {
			job->wrong++;
			continue;
		}
		char expected[64];
		snprintf(expected, sizeof(expected), "%d-%d\n", (int)job->number, (int)run);
		job->wrong += !Is(result.Output, expected) || result.ExitCode != 0;
		strings.Delete(memory.System(), &result.Output);
	}
	return nil;
}

Test(cframework/exec, ManyThreadsRunProgramsAtOnce) {
	Job work[jobs];
	ThreadRef running[jobs];
	Instant started = chrono.Now();
	for (int32 i = 0; i < jobs; i++) {
		work[i] = (Job){i, 0};
		running[i] = threads.New(memory.System(), RunJobs, &work[i], (ThreadOptions){});
	}
	int32 wrong = 0;
	for (int32 i = 0; i < jobs; i++) {
		Check(threads.Wait(running[i]) == nil);
		threads.Delete(&running[i]);
		wrong += work[i].wrong;
	}
	Check(wrong == 0);
	Check(chrono.Since(started) < 30 * chrono.Second);	 // a pipe leaked into another child would hold a wait up
}

Test(cframework/exec, StderrCanBeCapturedApart) {
	Shell shell;
	ProcessOptions options = {.Arguments = ShellArguments(&shell, "echo out; echo err >&2; echo more"), .Output = exec.OutputCaptureSeparately};
	ProcessResult result;
	Check(exec.Run(memory.System(), options, &result) == nil);
	Check(Is(result.Output, "out\nmore\n"));
	Check(Is(result.ErrorOutput, "err\n"));
	strings.Delete(memory.System(), &result.Output);
	strings.Delete(memory.System(), &result.ErrorOutput);

	options = (ProcessOptions){.Arguments = ShellArguments(&shell, "head -c 300000 /dev/zero >&2; echo done"), .Output = exec.OutputCaptureSeparately};
	Check(exec.Run(memory.System(), options, &result) == nil);	// more than a pipe holds on standard error alone
	Check(result.ErrorOutput.Length == 300000);
	Check(Is(result.Output, "done\n"));
	strings.Delete(memory.System(), &result.Output);
	strings.Delete(memory.System(), &result.ErrorOutput);
}

#endif

#if defined(cframework_os_windows)

// cmd.exe ends its lines with \r\n; `%i` is a loop variable typed at its prompt; a redirection goes first, since
// `echo err 1>&2` would print the space before it

Test(cframework/exec, WindowsRunsGiveTheExitCodeAndTheOutputInOrder) {
	Shell shell;
	ProcessResult result;
	Check(exec.Run(memory.System(), Capturing(&shell, "echo out& 1>&2 echo err& echo again& exit /b 3"), &result) == nil);
	Check(result.ExitCode == 3);
	Check(Is(result.Output, "out\r\nerr\r\nagain\r\n"));
	strings.Delete(memory.System(), &result.Output);

	ProcessOptions discarding = {.Arguments = ShellArguments(&shell, "echo lost& exit /b 0"), .Output = exec.OutputDiscard};
	Check(exec.Run(memory.System(), discarding, &result) == nil);
	Check(result.ExitCode == 0 && result.Output.Length == 0);

	Check(exec.Run(memory.System(), Capturing(&shell, "sort& echo done"), &result) == nil);	// input is empty: sort ends at once
	Check(Is(result.Output, "done\r\n"));
	strings.Delete(memory.System(), &result.Output);
}

Test(cframework/exec, WindowsProgramsAreFoundThroughPath) {
	string path;
	Check(exec.LookPath(memory.System(), NewStringOf("cmd"), &path) == nil);
	Check(filepath.IsAbs(path));
	Check(strings.HasSuffix(path, NewStringOf(".exe")) || strings.HasSuffix(path, NewStringOf(".EXE")));
	Check(!strings.Contains(path, NewStringOf("\\")));
	strings.Delete(memory.System(), &path);

	string folder = testing.TempDir();
	char file[600];
	snprintf(file, sizeof(file), "%.*s/tool.bat", (int)folder.Length, folder.Data);
	string batch = {file, strlen(file)};
	Check(os.WriteFileString(batch, NewStringOf("@echo hello\r\n"), (FileOptions){}) == nil);
	string words[] = {batch};
	ProcessRef process;
	Check(exec.New(memory.System(), &process, (ProcessOptions){.Arguments = stringArrayView(NewArrayOf(string, words))}) == errors.NotSupported);
}

Test(cframework/exec, WindowsFolderAndEnvironmentAreTheChildsOwn) {
	Shell shell;
	ProcessOptions options = Capturing(&shell, "cd");
	options.Dir = NewStringOf("C:/Windows");
	ProcessResult result;
	Check(exec.Run(memory.System(), options, &result) == nil);
	Check(Is(result.Output, "C:\\Windows\r\n"));
	strings.Delete(memory.System(), &result.Output);

	string entries[] = {NewStringOf("CFRAMEWORK_TEST=one two"), NewStringOf("HOMEPATH=/nowhere")};
	options = Capturing(&shell, "echo %CFRAMEWORK_TEST%^|%HOMEPATH%");
	options.Environment = stringArrayView(NewArrayOf(string, entries));
	Check(exec.Run(memory.System(), options, &result) == nil);
	Check(Is(result.Output, "one two|/nowhere\r\n"));
	strings.Delete(memory.System(), &result.Output);
}

Test(cframework/exec, WindowsOutputIsReadWhileTheProgramRuns) {
	Shell shell;
	char const* lines = "for /l %i in (1,1,6000) do @echo 0123456789012345678901234567890123456789012345678";
	ProcessResult result;
	Check(exec.Run(memory.System(), Capturing(&shell, lines), &result) == nil);	 // far more than a pipe holds
	Check(result.ExitCode == 0);
	Check(result.Output.Length == 6000 * 51);
	strings.Delete(memory.System(), &result.Output);

	ProcessOptions limited = Capturing(&shell, lines);
	limited.OutputLimit = 1000;
	Check(exec.Run(memory.System(), limited, &result) == nil);
	Check(result.Output.Length == 1000);
	strings.Delete(memory.System(), &result.Output);

	ProcessOptions apart = {.Arguments = ShellArguments(&shell, "echo out& 1>&2 echo err& echo more"), .Output = exec.OutputCaptureSeparately};
	Check(exec.Run(memory.System(), apart, &result) == nil);
	Check(Is(result.Output, "out\r\nmore\r\n"));
	Check(Is(result.ErrorOutput, "err\r\n"));
	strings.Delete(memory.System(), &result.Output);
	strings.Delete(memory.System(), &result.ErrorOutput);
}

Test(cframework/exec, WindowsWaitsTimeOutAndStopsEnd) {
	Shell shell;
	ProcessRef process;
	Check(exec.New(memory.System(), &process, Capturing(&shell, "echo begun& ping -n 30 127.0.0.1 >nul")) == nil);
	ProcessResult result;
	Instant started = chrono.Now();
	Check(exec.WaitTimeout(process, 300 * chrono.Millisecond, &result) == errors.Timeout);
	Check(chrono.Since(started) >= 300 * chrono.Millisecond);
	exec.Stop(process);
	Check(exec.WaitTimeout(process, 10 * chrono.Second, &result) == nil);
	Check(chrono.Since(started) < 10 * chrono.Second);
	Check(result.ExitCode == 1);  // what a stop ends it with
	Check(strings.HasPrefix(result.Output, NewStringOf("begun")));
	strings.Delete(memory.System(), &result.Output);
	exec.Delete(&process);

	Check(exec.New(memory.System(), &process, (ProcessOptions){.Arguments = ShellArguments(&shell, "ping -n 2 127.0.0.1 >nul& exit /b 9")}) == nil);
	Check(exec.WaitTimeout(process, 0, &result) == errors.Timeout);
	Check(exec.WaitTimeout(process, 10 * chrono.Second, &result) == nil);
	Check(result.ExitCode == 9);
	exec.Delete(&process);

	Check(exec.New(memory.System(), &process, Capturing(&shell, "ping -n 30 127.0.0.1 >nul")) == nil);
	started = chrono.Now();
	exec.Delete(&process);  // stops it
	Check(chrono.Since(started) < 10 * chrono.Second);
}

typedef struct {
	ProcessRef process;
	ProcessResult result;
	error err;
} Waiting;
DefineRef(Waiting);

static error WaitForIt(pointer context) {
	WaitingRef waiting = context;
	waiting->err = exec.Wait(waiting->process, &waiting->result);
	return nil;
}

Test(cframework/exec, WindowsAnotherThreadCanStopAProcess) {
	Shell shell;
	Waiting waiting = {};
	Check(exec.New(memory.System(), &waiting.process, (ProcessOptions){.Arguments = ShellArguments(&shell, "ping -n 30 127.0.0.1 >nul")}) == nil);
	ThreadRef waiter = threads.New(memory.System(), WaitForIt, &waiting, (ThreadOptions){});
	chrono.Sleep(200 * chrono.Millisecond);
	exec.Stop(waiting.process);
	Check(threads.Wait(waiter) == nil);
	threads.Delete(&waiter);
	Check(waiting.err == nil);
	Check(waiting.result.ExitCode == 1);
	exec.Delete(&waiting.process);

	MemoryCheckRef check = memory.NewCheck(memory.System());
	ArenaRef arena = memory.NewArena(memory.CheckAllocator(check));
	ProcessRef process;
	Check(exec.New(memory.ArenaAllocator(arena), &process, Capturing(&shell, "ping -n 30 127.0.0.1 >nul")) == nil);
	memory.DeleteArena(&arena);  // stops it
	Check(memory.CheckReport(check) == 0);
	memory.DeleteCheck(&check);
}

#endif
