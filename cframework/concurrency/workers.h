#ifndef cframework_concurrency_workers_h
#define cframework_concurrency_workers_h

//
// cframework/concurrency/workers: threads that run blocking work (compiles, DNS, file I/O) and send each
// finished job back on a channel.
// design.md section 12 ("WorkerPool"); under-the-hood.md section 5.
//
//		DefineChannel(Job);
//		static void Compile(pointer context) { JobRef job = context; job->Err = ...; }	// may block
//
//		WorkerPoolRef pool = workers.New(allocator, (WorkerPoolOptions){.Name = NewStringOf("compile")});
//		ChannelRef finished = JobChannelNew(allocator, 64);
//		err = JobChannelRunOn(pool, Compile, &job, finished);	// job is nil here until it comes back
//		...
//		while (JobChannelReceive(finished, &job) == nil) { ... job->Err ... }
//
// A job records its own outcome in its context, and that context is what comes back: nothing is allocated per job
// but its place in the queue. A plain thread receives from the channel; an event loop will watch it.
//

#include <cframework/concurrency/channels>
#include <cframework/memory>
#include <cframework/types>

typedef struct {
	usize Threads;	// 0: the processors this process may use; at least 2 in every case
	string Name;	// optional; the threads are named "<Name>-1", "<Name>-2", ...
} WorkerPoolOptions;  // the zero value means all defaults

// WorkerPool and WorkCode are in cframework/concurrency/channels, for DefineChannel's RunOn

// starts the threads; nil: out of memory, or the OS would not start them
WorkerPoolRef cframework_workers_New(AllocatorRef allocator, WorkerPoolOptions options);

// finishes the work already queued, waits for the threads, frees the pool, sets the reference to nil. Whoever
// owns `finished` must go on receiving meanwhile, or have given it room for every job.
void cframework_workers_Delete(WorkerPoolRefRef pool);

// runs `work(context)` on the pool and waits until it is done: a task waits on its loop, a thread blocks. A task's
// cancellation does not end the wait, since the work may hold the task's memory. nil, or errors.OutOfMemory.
[[nodiscard]] error cframework_workers_RunAndWait(WorkerPoolRef pool, WorkCode work, pointer context);

// Work is queued with DefineChannel's RunOn: JobChannelRunOn(pool, work, &job, finished). When `work` has run, the
// context is sent on `finished`, which carries the context's type. The context is handed over: the variable is nil
// until it comes back. nil, or errors.OutOfMemory with the context still the caller's. Work cannot be stopped
// midway: threads are never killed.

// ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~
// The package: cframework_workers_<Name> above is called or read as workers.<Name>. The table is constant, so an
// optimised build calls the functions directly and folds the constants.

typedef struct {
	typeof(cframework_workers_New)* New;
	typeof(cframework_workers_Delete)* Delete;
	typeof(cframework_workers_RunAndWait)* RunAndWait cframeworkMustUse;
} cframeworkWorkersPackage;

[[maybe_unused]] static cframeworkWorkersPackage const workers = {
	.New = cframework_workers_New,
	.Delete = cframework_workers_Delete,
	.RunAndWait = cframework_workers_RunAndWait,
};

#endif
