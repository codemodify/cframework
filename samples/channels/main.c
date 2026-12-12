//
// channels: passing work between threads, Go-style. A send hands the message over: the sender's reference becomes
// nil, so only one thread can reach it.
//
//		brick build && output/linux-amd64-debug/channels
//

#include <cframework/chrono>
#include <cframework/concurrency/channels>
#include <cframework/concurrency/threads>
#include <cframework/os>
#include <cframework/runtime>
#include <cframework/strings>

typedef struct {
	uint32 Number;
	uint64 Square;
} Job;
DefineRef(Job);
DefineChannel(Job);	 // JobChannelNew, JobChannelSend, JobChannelReceive, and the timeout forms

typedef struct {
	ChannelRef jobs;
	ChannelRef done;
} Pipes;
DefineRef(Pipes);

// receives jobs until the channel is closed and empty, squares each, and sends it back
static error Square(pointer context) {
	PipesRef pipes = context;
	JobRef job = nil;
	while (JobChannelReceive(pipes->jobs, &job) == nil) {
		job->Square = (uint64)job->Number * job->Number;
		JobChannelSend(pipes->done, &job);	// job is nil here: it belongs to the receiver now
	}
	return nil;
}

error Main() {
	AllocatorRef allocator = runtime.Allocator();
	enum { count = 6 };
	Pipes pipes = {JobChannelNew(allocator, 2), JobChannelNew(allocator, count)};  // 2: a sender waits while it is full
	if (pipes.jobs == nil || pipes.done == nil) {
		return errors.OutOfMemory;
	}
	ThreadRef worker = threads.New(allocator, Square, &pipes, (ThreadOptions){.Name = NewStringOf("squarer")});
	Job jobs[count];
	for (uint32 i = 0; i < count; i++) {
		jobs[i] = (Job){i + 1, 0};
		JobRef job = &jobs[i];
		JobChannelSend(pipes.jobs, &job);
	}
	channels.Close(pipes.jobs);	 // no more: the worker gets what is left, then channels.ErrClosed

	uint64 total = 0;
	JobRef back = nil;
	for (int32 i = 0; i < count && JobChannelReceive(pipes.done, &back) == nil; i++) {
		total += back->Square;
	}
	error late = JobChannelReceiveTimeout(pipes.done, &back, 20 * chrono.Millisecond);
	os.WriteStdout(strings.Format("the squares of 1 to {} add up to {}; one more: {}\n", FormatInt(count), FormatUint(total), FormatError(late)));

	error err = worker != nil ? threads.Wait(worker) : errors.OutOfMemory;
	threads.Delete(&worker);
	channels.Delete(&pipes.jobs);	 // empty, closed, nobody waiting
	channels.Delete(&pipes.done);
	return err;
}
