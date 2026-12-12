// what a thread returned cannot be ignored
#include <cframework/concurrency/threads>
error Example(ThreadRef thread);
error Example(ThreadRef thread) {
#ifndef cframework_negative_control
	threads.Wait(thread);
	return nil;
#else
	return threads.Wait(thread);
#endif
}
