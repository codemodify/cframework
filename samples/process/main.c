//
// process: programs found in PATH, run with their output captured, stopped when they take too long; the
// environment; and a pid file, which keeps a second copy from running.
//
//		brick build && output/linux-amd64-debug/process
//

#include <cframework/chrono>
#include <cframework/exec>
#include <cframework/os>
#include <cframework/runtime>
#include <cframework/strings>

#if defined(cframework_os_windows)
static string askSystem[] = {NewStringOf("cmd.exe"), NewStringOf("/c"), NewStringOf("ver")};
static string slow[] = {NewStringOf("ping.exe"), NewStringOf("-n"), NewStringOf("10"), NewStringOf("127.0.0.1")};
#else
static string askSystem[] = {NewStringOf("uname"), NewStringOf("-sr")};
static string slow[] = {NewStringOf("sleep"), NewStringOf("10")};
#endif

error Main() {
	AllocatorRef allocator = runtime.Allocator();
	// found in PATH, run, its output captured; nothing is left running or unreaped
	string found = {};
	error err = exec.LookPath(allocator, askSystem[0], &found);
	ProcessResult result = {};
	err = err != nil ? err : exec.Run(allocator, (ProcessOptions){.Arguments = stringArrayView(NewArrayOf(string, askSystem)), .Output = exec.OutputCapture}, &result);
	if (err == nil) {
		os.WriteStdout(strings.Format("{} says \"{}\", exit code {}\n", FormatString(found), FormatString(strings.TrimSpace(result.Output)), FormatInt(result.ExitCode)));
	}
	strings.Delete(allocator, &result.Output);
	strings.Delete(allocator, &found);

	// one that takes too long: waited for with a limit, then stopped; deleting it collects its end
	Deferred(exec, Delete) ProcessRef child = nil;
	err = err != nil ? err : exec.New(allocator, &child, (ProcessOptions){.Arguments = stringArrayView(NewArrayOf(string, slow)), .Output = exec.OutputDiscard});
	err = err != nil ? err : exec.WaitTimeout(child, 100 * chrono.Millisecond, &result);
	if (err == errors.Timeout) {
		exec.Stop(child);
		os.WriteStdout(strings.Format("{} was stopped after 100 ms\n", FormatString(slow[0])));
		err = nil;
	}

	// the environment, as views of it: nothing is copied
	string path = {};
	if (os.LookupEnv(NewStringOf("PATH"), &path)) {
		os.WriteStdout(strings.Format("PATH holds {} bytes\n", FormatUint(len(path))));
	}

	// a pid file, held while the program runs: a second copy is refused; a file a crash left behind is taken over
	PidFileRef held = nil;
	err = err != nil ? err : exec.HoldPidFile(allocator, NewStringOf("process-sample.pid"), &held);
	PidFileRef second = nil;
	if (err == nil && exec.HoldPidFile(allocator, NewStringOf("process-sample.pid"), &second) == errors.AlreadyExists) {
		os.WriteStdout(strings.Format("a second copy would be refused: the pid file is held\n"));
	}
	exec.ReleasePidFile(&held);	 // removes it
	return err;
}
