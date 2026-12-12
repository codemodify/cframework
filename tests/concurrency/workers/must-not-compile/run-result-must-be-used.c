// queueing can run out of memory, and then the context is still the caller's: the error cannot be ignored
#include <cframework/concurrency/workers>
typedef struct {
	uint64 Id;
} Job;
DefineRef(Job);
DefineChannel(Job);
void Work(pointer context);
void Example(WorkerPoolRef pool, ChannelRef finished, JobRef job);
void Example(WorkerPoolRef pool, ChannelRef finished, JobRef job) {
#ifndef cframework_negative_control
	JobChannelRunOn(pool, Work, &job, finished);
#else
	if (JobChannelRunOn(pool, Work, &job, finished) != nil) {
		return;
	}
#endif
}
