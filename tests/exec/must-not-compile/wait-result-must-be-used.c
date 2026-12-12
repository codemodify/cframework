// a wait can time out or lose output: its error cannot be ignored
#include <cframework/exec>
int32 Example(ProcessRef process);
int32 Example(ProcessRef process) {
	ProcessResult result = {};
#ifndef cframework_negative_control
	exec.Wait(process, &result);
#else
	if (exec.Wait(process, &result) != nil) {
		return -1;
	}
#endif
	return result.ExitCode;
}
