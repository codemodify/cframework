// pthread_getname_np, to see the threads' names
#define _GNU_SOURCE

#include <cframework/testing>

#include <cframework/chrono>
#include <cframework/concurrency/atomic>
#include <cframework/concurrency/channels>
#include <cframework/concurrency/threads>
#include <cframework/concurrency/workers>
#include <cframework/memory>

#if defined(cframework_os_linux)
#include <pthread.h>
#endif

typedef struct {
	int64 Number;
	int64 Square;
	char Thread[32];		// the name of the thread it ran on
	AtomicInt32* together;	// jobs that wait until this many have started
	int32 needed;
	bool met;
} Job;
DefineRef(Job);
DefineChannel(Job);
DefineChannel(uint64);  // for the wrong-type test

static void Square(pointer context) {
	JobRef job = context;
	job->Square = job->Number * job->Number;
#if defined(cframework_os_linux)
	pthread_getname_np(pthread_self(), job->Thread, sizeof(job->Thread));
#endif
}

// returns once `needed` jobs have started, all of them at the same time: proof they run in parallel
static void MeetTheOthers(pointer context) {
	JobRef job = context;
	atomic.AddInt32(job->together, 1);
	Instant deadline = chrono.Add(chrono.Now(), 10 * chrono.Second);
	while (atomic.LoadInt32(job->together) < job->needed && chrono.Until(deadline) > 0) {
		chrono.Sleep(1 * chrono.Millisecond);
	}
	job->met = atomic.LoadInt32(job->together) >= job->needed;
}

static void Nap(pointer context) {
	(void)context;
	chrono.Sleep(2 * chrono.Millisecond);
}

enum { manyJobs = 200 };

Test(cframework/concurrency/workers, FinishedJobsComeBackOnTheChannel) {
	WorkerPoolRef pool = workers.New(memory.System(), (WorkerPoolOptions){.Threads = 4});
	Check(pool != nil);
	ChannelRef finished = JobChannelNew(memory.System(), 4);  // smaller than the work: the threads wait to send
	static Job jobs[manyJobs];
	for (int32 i = 0; i < manyJobs; i++) {
		jobs[i] = (Job){.Number = i};
		JobRef job = &jobs[i];
		Check(JobChannelRunOn(pool, Square, &job, finished) == nil);
		Check(job == nil);	// handed over
	}
	int32 wrong = 0;
	for (int32 i = 0; i < manyJobs; i++) {
		JobRef job;
		Check(JobChannelReceive(finished, &job) == nil);
		wrong += job->Square != job->Number * job->Number;
	}
	Check(wrong == 0);
	workers.Delete(&pool);
	Check(pool == nil);
	workers.Delete(&pool);  // deleting nil does nothing
	channels.Delete(&finished);
}

Test(cframework/concurrency/workers, JobsRunAtTheSameTime) {
	WorkerPoolRef pool = workers.New(memory.System(), (WorkerPoolOptions){.Threads = 4});
	ChannelRef finished = JobChannelNew(memory.System(), 4);
	AtomicInt32 together = {};
	Job jobs[4];
	for (int32 i = 0; i < 4; i++) {
		jobs[i] = (Job){.together = &together, .needed = 4};
		JobRef job = &jobs[i];
		Check(JobChannelRunOn(pool, MeetTheOthers, &job, finished) == nil);
	}
	int32 met = 0;
	for (int32 i = 0; i < 4; i++) {
		JobRef job;
		Check(JobChannelReceive(finished, &job) == nil);
		met += job->met;
	}
	Check(met == 4);
	workers.Delete(&pool);
	channels.Delete(&finished);
}

Test(cframework/concurrency/workers, APoolHasAtLeastTwoThreads) {
	WorkerPoolRef pool = workers.New(memory.System(), (WorkerPoolOptions){.Threads = 1});
	ChannelRef finished = JobChannelNew(memory.System(), 2);
	AtomicInt32 together = {};
	Job jobs[2];
	for (int32 i = 0; i < 2; i++) {
		jobs[i] = (Job){.together = &together, .needed = 2};
		JobRef job = &jobs[i];
		Check(JobChannelRunOn(pool, MeetTheOthers, &job, finished) == nil);
	}
	for (int32 i = 0; i < 2; i++) {
		JobRef job;
		Check(JobChannelReceive(finished, &job) == nil);
		Check(job->met);
	}
	workers.Delete(&pool);
	channels.Delete(&finished);
	Check(threads.ProcessorCount() >= 1);
}

Test(cframework/concurrency/workers, ThePoolsThreadsAreNamed) {
	WorkerPoolRef pool = workers.New(memory.System(), (WorkerPoolOptions){.Threads = 2, .Name = NewStringOf("compile")});
	ChannelRef finished = JobChannelNew(memory.System(), 1);
	Job job = {.Number = 3};
	JobRef running = &job;
	Check(JobChannelRunOn(pool, Square, &running, finished) == nil);
	Check(JobChannelReceive(finished, &running) == nil);
	Check(running == &job && job.Square == 9);
#if defined(cframework_os_linux)
	Check(strcmp(job.Thread, "compile-1") == 0 || strcmp(job.Thread, "compile-2") == 0);
#endif
	workers.Delete(&pool);
	channels.Delete(&finished);
}

Test(cframework/concurrency/workers, DeletingThePoolFinishesTheQueuedWork) {
	WorkerPoolRef pool = workers.New(memory.System(), (WorkerPoolOptions){.Threads = 2});
	ChannelRef finished = JobChannelNew(memory.System(), 50);
	Job jobs[50];
	for (int32 i = 0; i < 50; i++) {
		jobs[i] = (Job){.Number = i};
		JobRef job = &jobs[i];
		Check(JobChannelRunOn(pool, Nap, &job, finished) == nil);
	}
	workers.Delete(&pool);  // 50 naps on two threads: still running when this starts
	int32 back = 0;
	JobRef job;
	while (JobChannelReceiveTimeout(finished, &job, 0) == nil) {
		back++;
	}
	Check(back == 50);
	channels.Delete(&finished);
}

Test(cframework/concurrency/workers, RunningOutOfMemoryLeavesNothingBehind) {
	MemoryCheckRef check = memory.NewCheck(memory.System());
	usize failures = 0;
	for (usize failing = 1; failing <= 16; failing++) {
		memory.CheckFailAllocation(check, failing);
		WorkerPoolRef pool = workers.New(memory.CheckAllocator(check), (WorkerPoolOptions){.Threads = 3});
		if (pool == nil) {
			failures++;
		}
		workers.Delete(&pool);
	}
	Check(failures >= 6);  // the pool, its lock, condition, thread list, each thread; the queue tries again later

	// a pool whose queue got no room when it was made (the list tries again on its first append), then a run
	// whose allocation fails: the job must stay the caller's
	ChannelRef finished = JobChannelNew(memory.System(), 8);
	usize runFailures = 0;
	for (usize failing = 1; failing <= 16; failing++) {
		memory.CheckFailAllocation(check, failing);
		WorkerPoolRef pool = workers.New(memory.CheckAllocator(check), (WorkerPoolOptions){.Threads = 2});
		if (pool == nil) {
			continue;
		}
		Job job = {.Number = 5};
		JobRef running = &job;
		memory.CheckFailAllocation(check, 1);
		error err = JobChannelRunOn(pool, Square, &running, finished);
		if (err == errors.OutOfMemory) {
			runFailures++;
			Check(running == &job);	 // still the caller's
			Check(JobChannelRunOn(pool, Square, &running, finished) == nil);
		}
		Check(running == nil);
		Check(JobChannelReceive(finished, &running) == nil && running->Square == 25);
		workers.Delete(&pool);
	}
	Check(runFailures >= 1);
	channels.Delete(&finished);
	Check(memory.CheckReport(check) == 0);
	memory.DeleteCheck(&check);
}

Test(cframework/concurrency/workers, AnArenaStopsItsPool) {
	MemoryCheckRef check = memory.NewCheck(memory.System());
	ChannelRef finished = JobChannelNew(memory.System(), 20);
	ArenaRef arena = memory.NewArena(memory.CheckAllocator(check));
	WorkerPoolRef pool = workers.New(memory.ArenaAllocator(arena), (WorkerPoolOptions){.Threads = 3});
	Check(pool != nil);
	Job jobs[20];
	for (int32 i = 0; i < 20; i++) {
		jobs[i] = (Job){.Number = i};
		JobRef job = &jobs[i];
		Check(JobChannelRunOn(pool, Nap, &job, finished) == nil);
	}
	memory.DeleteArena(&arena);  // tells the threads to stop, which they do once the queue is empty
	int32 back = 0;
	JobRef job;
	while (JobChannelReceiveTimeout(finished, &job, 0) == nil) {
		back++;
	}
	Check(back == 20);
	channels.Delete(&finished);
	Check(memory.CheckReport(check) == 0);
	memory.DeleteCheck(&check);
}

Test(cframework/concurrency/workers, AFinishedChannelOfAnotherTypePanics) {
	WorkerPoolRef pool = workers.New(memory.System(), (WorkerPoolOptions){});
	ChannelRef finished = uint64ChannelNew(memory.System(), 1);
	Job job = {};
	JobRef running = &job;
	CheckPanics("a context of another type than the finished channel carries", (void)!JobChannelRunOn(pool, Square, &running, finished));
	workers.Delete(&pool);
	channels.Delete(&finished);
}
