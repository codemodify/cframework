//
// Step 10 of 10: threads and channels.
//
// With pthreads, threads share memory and the locking is yours. cframework has threads too, and a thread's function
// returns an error, which threads.Wait hands back. It also has channels, as in Go: one thread sends a message,
// another receives it, and the channel does the locking and the waiting.
//
// A send hands the message over: the sender's pointer is nil afterwards, so only one thread can reach the message.
// Closing a channel says no more will come; a receiver gets what is left, then channels.ErrClosed.
//
// Here a worker thread receives numbers and adds up their squares.
//
//		brick build && output/linux-amd64-debug/10-threads
//

#include <cframework/concurrency/channels>
#include <cframework/concurrency/threads>
#include <cframework/os>
#include <cframework/runtime>
#include <cframework/strings>

typedef struct {
	uint64 Number;
} Job;
DefineRef(Job);
DefineChannel(Job);	 // JobChannelNew, JobChannelSend, JobChannelReceive

typedef struct {
	ChannelRef jobs;
	uint64 total;
} Worker;
DefineRef(Worker);

// runs on its own thread, until the channel is closed and empty
static error Work(pointer context) {
	WorkerRef worker = context;
	JobRef job = nil;
	while (JobChannelReceive(worker->jobs, &job) == nil) {	// waits for the next job
		worker->total += job->Number * job->Number;
	}
	return nil;
}

error Main() {
	AllocatorRef allocator = runtime.Allocator();
	Worker worker = {.jobs = JobChannelNew(allocator, 4)};	// room for 4 jobs: a sender waits while it is full
	if (worker.jobs == nil) {
		return errors.OutOfMemory;
	}
	ThreadRef thread = threads.New(allocator, Work, &worker, (ThreadOptions){.Name = NewStringOf("worker")});
	if (thread == nil) {
		channels.Delete(&worker.jobs);
		return errors.OutOfMemory;
	}

	Job jobs[10];
	for (uint64 i = 0; i < 10; i++) {
		jobs[i].Number = i + 1;
		JobRef job = &jobs[i];
		JobChannelSend(worker.jobs, &job);	// job is nil now: the message is the worker's
	}
	channels.Close(worker.jobs);  // no more jobs

	error err = threads.Wait(thread);  // the worker's own error, once it has ended
	threads.Delete(&thread);
	channels.Delete(&worker.jobs);
	os.WriteStdout(strings.Format("the squares of 1 to 10 add up to {}\n", FormatUint(worker.total)));
	return err;
}
