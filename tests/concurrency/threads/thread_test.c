// pthread_getname_np, to see the name a thread was given
#define _GNU_SOURCE

#include <cframework/testing>

#include <cframework/chrono>
#include <cframework/concurrency/atomic>
#include <cframework/concurrency/threads>
#include <cframework/memory>

#if defined(cframework_os_linux)
#include <pthread.h>
#endif

DefineArrayFunctions(uint64);

typedef struct {
	AtomicInt32 runs;
	AtomicBool finished;
	Duration nap;	   // how long the thread sleeps before it finishes
	error result;	   // what it returns
	char name[32];	   // the name the OS has for it
	AllocatorRef allocator;	 // for threads that allocate
} Work;
DefineRef(Work);

static error DoWork(pointer context) {
	WorkRef work = context;
	atomic.AddInt32(&work->runs, 1);
	chrono.Sleep(work->nap);
#if defined(cframework_os_linux)
	pthread_getname_np(pthread_self(), work->name, sizeof(work->name));
#endif
	atomic.StoreBool(&work->finished, true);
	return work->result;
}

// a large array on the stack: proves the stack asked for is there
static error UseTheStack(pointer context) {
	(void)context;
	byte volatile big[192 * 1024];
	for (usize i = 0; i < sizeof(big); i += 4096) {
		big[i] = (byte)(i / 4096 + 1);
	}
	return big[4096] == 2 ? nil : errors.Timeout;  // read back, so the array is not optimised away
}

Test(cframework/concurrency/threads, ThreadsRunAndReturnTheirError) {
	Work work = {.result = errors.Timeout};
	ThreadRef thread = threads.New(memory.System(), DoWork, &work, (ThreadOptions){});
	Check(thread != nil);
	Check(threads.Wait(thread) == errors.Timeout);
	Check(threads.Wait(thread) == errors.Timeout);  // waiting again gives the same answer
	Check(atomic.LoadInt32(&work.runs) == 1);
	threads.Delete(&thread);
	Check(thread == nil);
	threads.Delete(&thread);	// deleting nil does nothing
}

Test(cframework/concurrency/threads, DeleteThreadWaitsForTheThread) {
	Work work = {.nap = 20 * chrono.Millisecond};
	ThreadRef thread = threads.New(memory.System(), DoWork, &work, (ThreadOptions){});
	Check(thread != nil);
	threads.Delete(&thread);
	Check(atomic.LoadBool(&work.finished));
}

Test(cframework/concurrency/threads, ThreadsGetTheirName) {
	Work work = {};
	ThreadRef thread = threads.New(memory.System(), DoWork, &work, (ThreadOptions){.Name = NewStringOf("dns")});
	Check(threads.Wait(thread) == nil);
	threads.Delete(&thread);
#if defined(cframework_os_linux)
	Check(strcmp(work.name, "dns") == 0);
#endif

	Work longer = {};
	thread = threads.New(memory.System(), DoWork, &longer, (ThreadOptions){.Name = NewStringOf("resolver-for-relays")});
	Check(threads.Wait(thread) == nil);
	threads.Delete(&thread);
#if defined(cframework_os_linux)
	Check(strcmp(longer.name, "resolver-for-re") == 0);  // Linux keeps 15 bytes
#endif
}

Test(cframework/concurrency/threads, ThreadsGetTheStackTheyAskFor) {
	ThreadRef thread = threads.New(memory.System(), UseTheStack, nil, (ThreadOptions){.StackSize = 512 * 1024});
	Check(thread != nil);
	Check(threads.Wait(thread) == nil);
	threads.Delete(&thread);

	thread = threads.New(memory.System(), DoWork, &(Work){}, (ThreadOptions){.StackSize = 1});	 // raised to what pthread accepts
	Check(thread != nil);
	Check(threads.Wait(thread) == nil);
	threads.Delete(&thread);
}

Test(cframework/concurrency/threads, NewThreadReportsOutOfMemory) {
	MemoryCheckRef check = memory.NewCheck(memory.System());
	memory.CheckFailAllocation(check, 1);
	Work work = {};
	Check(threads.New(memory.CheckAllocator(check), DoWork, &work, (ThreadOptions){}) == nil);
	Check(atomic.LoadInt32(&work.runs) == 0);
	Check(memory.CheckReport(check) == 0);
	memory.DeleteCheck(&check);
}

Test(cframework/concurrency/threads, AnArenaWaitsForItsThreads) {
	MemoryCheckRef check = memory.NewCheck(memory.System());
	ArenaRef arena = memory.NewArena(memory.CheckAllocator(check));
	Work first = {.nap = 20 * chrono.Millisecond};
	Work second = {.nap = 10 * chrono.Millisecond};
	Check(threads.New(memory.ArenaAllocator(arena), DoWork, &first, (ThreadOptions){}) != nil);
	Check(threads.New(memory.ArenaAllocator(arena), DoWork, &second, (ThreadOptions){}) != nil);
	memory.DeleteArena(&arena);  // waits for both before their records go
	Check(atomic.LoadBool(&first.finished));
	Check(atomic.LoadBool(&second.finished));
	Check(memory.CheckReport(check) == 0);
	memory.DeleteCheck(&check);
}

Test(cframework/concurrency/threads, AThreadDeletedBeforeItsArenaIsNotWaitedForTwice) {
	ArenaRef arena = memory.NewArena(memory.System());
	Work work = {};
	ThreadRef thread = threads.New(memory.ArenaAllocator(arena), DoWork, &work, (ThreadOptions){});
	Check(threads.Wait(thread) == nil);
	threads.Delete(&thread);	// removes its cleanup, so the arena does not wait for it again
	memory.DeleteArena(&arena);
	Check(atomic.LoadInt32(&work.runs) == 1);
}

// ~~~~ the memory check is shared by every thread when it is the program's allocator

enum { allocators = 4, allocations = 2000 };

static error AllocateAndFree(pointer context) {
	AllocatorRef allocator = context;
	for (int32 i = 0; i < allocations; i++) {
		uint64Ref value = NewValue(allocator, uint64);
		if (value == nil) {
			return errors.OutOfMemory;
		}
		*value = (uint64)i;
		uint64Array several = uint64ArrayNew(allocator, (usize)(i % 7) + 1);
		DeleteValue(allocator, &value);
		uint64ArrayDelete(allocator, &several);
	}
	return nil;
}

Test(cframework/concurrency/threads, TheMemoryCheckIsSafeAcrossThreads) {
	MemoryCheckRef check = memory.NewCheck(memory.System());
	ThreadRef running[allocators];
	for (int32 i = 0; i < allocators; i++) {
		running[i] = threads.New(memory.System(), AllocateAndFree, memory.CheckAllocator(check), (ThreadOptions){});
		Check(running[i] != nil);
	}
	for (int32 i = 0; i < allocators; i++) {
		Check(threads.Wait(running[i]) == nil);
		threads.Delete(&running[i]);
	}
	Check(memory.CheckReport(check) == 0);
	memory.DeleteCheck(&check);
}
