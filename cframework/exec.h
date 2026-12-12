#ifndef cframework_exec_h
#define cframework_exec_h

//
// cframework/exec: starting programs and waiting for them.
// design.md section 12 ("Process"); under-the-hood.md section 10.
//
//		string command[] = {NewStringOf("gcc"), NewStringOf("-c"), NewStringOf("main.c")};
//		ProcessResult result;
//		error err = exec.Run(allocator, (ProcessOptions){
//			.Arguments = stringArrayView(NewArrayOf(string, command)),
//			.Output = exec.OutputCapture,
//		}, &result);
//		if (err != nil) return err;					// it could not be started, or not waited for
//		if (result.ExitCode != 0) { ... }			// it ran and failed: result.Output says why
//		strings.Delete(allocator, &result.Output);
//
// Input is always the null device: programs started in parallel never fight over the terminal. Only standard
// input, output and error reach the program; every other file stays with this one. A process is never left
// behind: deleting a running one stops it, and its end is always collected.
//

#include <cframework/chrono>
#include <cframework/memory>
#include <cframework/types>

typedef enum : uint8 {
	cframework_exec_OutputInherit, // its standard output and error are this program's
	cframework_exec_OutputCapture, // both are kept, together, in the order written, for the result
	cframework_exec_OutputDiscard, // both go to the null device
	cframework_exec_OutputCaptureSeparately,	 // both are kept, each on its own: standard error in the result's ErrorOutput
} ProcessOutput;

typedef struct {
	stringArrayMC Arguments;	  // the program first; without a `/` it is looked for in PATH
	string Dir;					  // the folder it runs in; empty: this process's current folder
	stringArrayMC Environment;	  // "NAME=value" entries added to, or replacing, what this process has
	ProcessOutput Output;
	usize OutputLimit;			  // the most bytes of captured output kept, of each; the rest is read and dropped; 0: 4 MB
} ProcessOptions;

typedef struct {
	int32 ExitCode;	 // 0 to 255; 128 + the signal when a signal ended it, as shells say
	int32 Signal;	 // the signal that ended it, on unix; 0 when it exited by itself
	string Output;		 // what it wrote, when captured, from the process's allocator: free with strings.Delete
	string ErrorOutput;	 // what it wrote to standard error, when captured separately; free the same way
} ProcessResult;
DefineRef(ProcessResult);

typedef struct Process Process;	 // contents private to the implementation
DefineRef(Process);

// starts it. errors.NotFound: no such program or folder; errors.PermissionDenied: not allowed to run it; errors.NotSupported:
// an argument or setting holds a zero byte, which the OS cannot pass on
[[nodiscard]] error cframework_exec_New(AllocatorRef allocator, ProcessRefRef process, ProcessOptions options);

// waits until it has ended. nil whatever its exit code; errors.OutOfMemory: its output could not all be kept, though
// the exit code is set. The captured output goes to the first wait that returns nil; later ones give it empty.
[[nodiscard]] error cframework_exec_Wait(ProcessRef process, ProcessResultRef result);

// the same, giving up after `timeout` with errors.Timeout; it keeps running, and a later wait carries on. 0: only checks.
[[nodiscard]] error cframework_exec_WaitTimeout(ProcessRef process, Duration timeout, ProcessResultRef result);

// ends it at once, if it has not ended (SIGKILL, TerminateProcess); from any thread. A wait still collects its end.
void cframework_exec_Stop(ProcessRef process);

// stops it if it is still running, collects its end, frees it, sets the reference to nil; usable with Deferred
void cframework_exec_Delete(ProcessRefRef process);

// starts, waits, deletes: the common case
[[nodiscard]] error cframework_exec_Run(AllocatorRef allocator, ProcessOptions options, ProcessResultRef result);

// where a program is, found as exec.New finds it: a name without a `/` through PATH; from the allocator, free
// with strings.Delete
[[nodiscard]] error cframework_exec_LookPath(AllocatorRef allocator, string name, stringRef path);

// ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~
// A pid file: this process's id in a file, held while the program runs, so a second copy is refused.
//
//		PidFileRef pidFile;
//		error err = exec.HoldPidFile(allocator, NewStringOf("/run/gatewayd.pid"), &pidFile);	// errors.AlreadyExists: one runs
//		...
//		exec.ReleasePidFile(&pidFile);
//
// The hold goes with the process however it ends, so a file a crash left behind is taken over. Programs stay in the
// foreground (no daemonizing: systemd, procd, launchd and Windows services expect that).

typedef struct PidFile PidFile;	 // contents private to the implementation
DefineRef(PidFile);

// writes the id, followed by a line end, and holds the file: errors.AlreadyExists while another holds it, the
// file's own errors otherwise (errors.NotFound for a missing folder, errors.PermissionDenied). On success `pidFile`
// is set; on an error it is nil.
[[nodiscard]] error cframework_exec_HoldPidFile(AllocatorRef allocator, string path, PidFileRefRef pidFile);

// removes the file and lets it go; sets the reference to nil; usable with Deferred
void cframework_exec_ReleasePidFile(PidFileRefRef pidFile);

// ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~
// The package: cframework_exec_<Name> above is called or read as exec.<Name>. The table is constant, so an
// optimised build calls the functions directly and folds the constants.

typedef struct {
	typeof(cframework_exec_New)* New cframeworkMustUse;
	typeof(cframework_exec_Wait)* Wait cframeworkMustUse;
	typeof(cframework_exec_WaitTimeout)* WaitTimeout cframeworkMustUse;
	typeof(cframework_exec_Stop)* Stop;
	typeof(cframework_exec_Delete)* Delete;
	typeof(cframework_exec_Run)* Run cframeworkMustUse;
	typeof(cframework_exec_LookPath)* LookPath cframeworkMustUse;
	typeof(cframework_exec_HoldPidFile)* HoldPidFile cframeworkMustUse;
	typeof(cframework_exec_ReleasePidFile)* ReleasePidFile;
	ProcessOutput OutputInherit;
	ProcessOutput OutputCapture;
	ProcessOutput OutputDiscard;
	ProcessOutput OutputCaptureSeparately;
} cframeworkExecPackage;

[[maybe_unused]] static cframeworkExecPackage const exec = {
	.New = cframework_exec_New,
	.Wait = cframework_exec_Wait,
	.WaitTimeout = cframework_exec_WaitTimeout,
	.Stop = cframework_exec_Stop,
	.Delete = cframework_exec_Delete,
	.Run = cframework_exec_Run,
	.LookPath = cframework_exec_LookPath,
	.HoldPidFile = cframework_exec_HoldPidFile,
	.ReleasePidFile = cframework_exec_ReleasePidFile,
	.OutputInherit = cframework_exec_OutputInherit,
	.OutputCapture = cframework_exec_OutputCapture,
	.OutputDiscard = cframework_exec_OutputDiscard,
	.OutputCaptureSeparately = cframework_exec_OutputCaptureSeparately,
};

#endif
