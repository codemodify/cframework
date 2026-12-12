#include <cframework/chrono>
#include <cframework/concurrency/locks>
#include <cframework/concurrency/threads>
#include <cframework/concurrency/workers>
#include <cframework/memory>

#include <stdio.h>	// snprintf, for the threads' names

// Portable: built on Thread, Mutex, Condition and Channel. The queue is a list under the mutex, read from `head`;
// when the front half has been taken, the rest moves up, so a pool that is never idle does not grow for ever.
// Only RunOn (cframeworkWorkerPoolRun) adds to the list, on the owner's thread, so an arena may be the pool's allocator.
//
// With an arena, the pool's own cleanup is registered after its threads', so it runs first: it tells the threads
// to stop, and their cleanups then wait for them.

typedef struct {
	WorkCode work;
	pointer context;
	usize contextSize;
	ChannelRef finished;			 // where the context goes back; nil for RunAndWait, which is told by `done`
	void (*done)(pointer argument);
	pointer doneArgument;
} WorkItem;
DefineArray(WorkItem);
DefineArray(ThreadRef);

struct WorkerPool {
	MutexRef mutex;
	ConditionRef queued;  // work was queued, or the pool is stopping
	WorkItemList queue;	  // waiting from `head` on; under the mutex
	usize head;
	bool stopping;
	ThreadRefArray threads;
	AllocatorRef allocator;
	pointer cleanup;
};

enum { nameRoom = 32 };

static error workerRun(pointer context) {
	WorkerPoolRef pool = context;
	for (;;) {
		locks.Lock(pool->mutex);
		while (pool->head == pool->queue.Length && !pool->stopping) {
			locks.Wait(pool->queued, pool->mutex);
		}
		if (pool->head == pool->queue.Length) {	 // stopping, and nothing is left to do
			locks.Unlock(pool->mutex);
			return nil;
		}
		WorkItem item = pool->queue.Data[pool->head++];
		locks.Unlock(pool->mutex);
		item.work(item.context);
		if (item.finished != nil) {
			cframeworkChannelSend(item.finished, &item.context, item.contextSize);
		} else {
			item.done(item.doneArgument);
		}
	}
}

static void poolStop(WorkerPoolRef pool) {
	locks.Lock(pool->mutex);
	pool->stopping = true;
	locks.Broadcast(pool->queued);
	locks.Unlock(pool->mutex);
}

static void poolCleanup(pointer object) { poolStop(object); }

// what NewWorkerPool made so far, and the pool itself
static void poolDelete(WorkerPoolRef pool) {
	if (pool->mutex != nil && pool->queued != nil) {
		poolStop(pool);
	}
	for (usize i = 0; i < pool->threads.Length; i++) {
		threads.Delete(&pool->threads.Data[i]);  // waits for it; nil is ignored
	}
	memory.RemoveCleanup(pool->allocator, pool->cleanup);
	ThreadRefArrayDelete(pool->allocator, &pool->threads);
	WorkItemListDelete(&pool->queue);
	locks.DeleteCondition(&pool->queued);
	locks.DeleteMutex(&pool->mutex);
	cframeworkFree(pool->allocator, pool, 1, sizeof(WorkerPool), alignof(WorkerPool), cframeworkAllocationHere);
}

WorkerPoolRef cframework_workers_New(AllocatorRef allocator, WorkerPoolOptions options) {
	Ensure(allocator != nil);
	usize count = options.Threads != 0 ? options.Threads : threads.ProcessorCount();
	if (count < 2) {
		count = 2;	// one slow job (a DNS server that does not answer) must not hold up every other
	}
	WorkerPoolRef pool = cframeworkAllocate(allocator, 1, sizeof(WorkerPool), alignof(WorkerPool), cframeworkAllocationHere);
	if (pool == nil) {
		return nil;
	}
	pool->allocator = allocator;
	pool->mutex = locks.NewMutex(allocator);
	pool->queued = locks.NewCondition(allocator);
	pool->queue = WorkItemListNew(allocator, (ListOptions){});
	pool->threads = ThreadRefArrayNew(allocator, count);
	bool ready = pool->mutex != nil && pool->queued != nil && pool->threads.Length == count;
	for (usize i = 0; ready && i < count; i++) {
		char name[nameRoom];
		int length = 0;
		if (options.Name.Length > 0) {
			usize kept = options.Name.Length < nameRoom - 12 ? options.Name.Length : nameRoom - 12;
			length = snprintf(name, sizeof(name), "%.*s-%lu", (int)kept, options.Name.Data, (unsigned long)(i + 1));
		}
		ThreadOptions threadOptions = {.Name = {name, length > 0 ? (usize)length : 0}};
		pool->threads.Data[i] = threads.New(allocator, workerRun, pool, threadOptions);
		ready = pool->threads.Data[i] != nil;
	}
	if (ready && memory.AddCleanup(allocator, poolCleanup, pool, &pool->cleanup) != nil) {
		ready = false;
	}
	if (!ready) {
		poolDelete(pool);
		return nil;
	}
	return pool;
}

void cframework_workers_Delete(WorkerPoolRefRef pool) {
	Ensure(pool != nil);
	WorkerPoolRef deleting = *pool;
	if (deleting == nil) {
		return;
	}
	poolDelete(deleting);
	*pool = nil;
}

// on the owner's thread
static error poolQueue(WorkerPoolRef pool, WorkItem item) {
	locks.Lock(pool->mutex);
	if (pool->head > 0 && pool->head * 2 >= pool->queue.Length) {
		usize waiting = pool->queue.Length - pool->head;
		if (waiting > 0) {
			memmove(pool->queue.Data, pool->queue.Data + pool->head, waiting * sizeof(WorkItem));
		}
		pool->queue.Length = waiting;
		pool->head = 0;
	}
	error err = append(&pool->queue, item);
	if (err == nil) {
		locks.Signal(pool->queued);
	}
	locks.Unlock(pool->mutex);
	return err != nil ? errors.OutOfMemory : nil;  // the list has no limit, so it can only have run out
}

error cframeworkWorkerPoolRun(WorkerPoolRef pool, WorkCode work, pointer context, usize contextSize, ChannelRef finished) {
	Ensure(pool != nil);
	Ensure(work != nil);
	Ensure(context != nil);
	Ensure(finished != nil);
	if (cframeworkChecks && contextSize != cframeworkChannelMessageSize(finished)) {
		Panic("a context of another type than the finished channel carries");	// here, not later on a pool thread
	}
	pointer handed;
	memcpy(&handed, context, sizeof(handed));
	Ensure(handed != nil);	// a job with nothing to work on
	error err = poolQueue(pool, (WorkItem){work, handed, contextSize, finished, nil, nil});
	if (err != nil) {
		return err;
	}
	pointer none = nil;
	memcpy(context, &none, sizeof(none));  // handed over
	return nil;
}

// ~~~~ RunAndWait: the pool thread tells the waiter itself, a task or a thread, under a lock the waiter reads `done`
// under too, so the waiter cannot go (and its memory with it) while it is being told

typedef struct {
	MutexRef mutex;		  // the system allocator's, as is `ended`
	ConditionRef ended;	  // a waiting thread's
	pointer task;		  // or the waiting task
	bool done;
} Awaited;

static void awaitedDone(pointer argument) {
	Awaited* awaited = argument;
	locks.Lock(awaited->mutex);
	awaited->done = true;
	if (awaited->task != nil) {
		cframeworkTaskHooksInstalled()->wake(awaited->task);
	} else {
		locks.Signal(awaited->ended);
	}
	locks.Unlock(awaited->mutex);
}

static bool awaitedIsDone(Awaited* awaited) {
	locks.Lock(awaited->mutex);
	bool done = awaited->done;
	locks.Unlock(awaited->mutex);
	return done;
}

// the task's loop is closed by an arena while the work runs: the task's memory may be the work's context, so it stays
// until the work is done
static void awaitedLeave(pointer argument) {
	while (!awaitedIsDone(argument)) {
		chrono.Sleep(chrono.Millisecond);
	}
}

error cframework_workers_RunAndWait(WorkerPoolRef pool, WorkCode work, pointer context) {
	Ensure(pool != nil);
	Ensure(work != nil);
	Awaited awaited = {.task = cframeworkCurrentTask()};
	awaited.mutex = locks.NewMutex(memory.System());
	awaited.ended = awaited.task == nil ? locks.NewCondition(memory.System()) : nil;
	error err = awaited.mutex != nil && (awaited.task != nil || awaited.ended != nil) ? nil : errors.OutOfMemory;
	err = err != nil ? err : poolQueue(pool, (WorkItem){work, context, 0, nil, awaitedDone, &awaited});
	if (err == nil && awaited.task != nil) {
		cframeworkTaskHooks const* hooks = cframeworkTaskHooksInstalled();
		hooks->leaving(awaitedLeave, &awaited);
		while (!awaitedIsDone(&awaited)) {
			hooks->parkThrough();  // not ended by a cancellation: the work may hold the task's memory
		}
		hooks->leaving(nil, nil);
	} else if (err == nil) {
		locks.Lock(awaited.mutex);
		while (!awaited.done) {
			locks.Wait(awaited.ended, awaited.mutex);
		}
		locks.Unlock(awaited.mutex);
	}
	if (awaited.ended != nil) {
		locks.DeleteCondition(&awaited.ended);
	}
	if (awaited.mutex != nil) {
		locks.DeleteMutex(&awaited.mutex);
	}
	return err;
}
