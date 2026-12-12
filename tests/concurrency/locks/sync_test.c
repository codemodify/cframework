#include <cframework/testing>

#include <cframework/chrono>
#include <cframework/concurrency/locks>
#include <cframework/concurrency/threads>
#include <cframework/memory>

enum { workers = 4, rounds = 20000 };

typedef struct {
	uint64 BytesSent;
	int32 Connections;
} Stats;
DefineRef(Stats);

typedef struct {
	byte Bytes[64];
} __attribute__((aligned(64))) Wide;
DefineRef(Wide);

// what the threads of one test share
typedef struct {
	MutexRef mutex;
	ConditionRef changed;
	GuardedRef stats;
	uint64 counter;	 // under the mutex
	bool ready;		 // under the mutex
	int32 woken;	 // under the mutex
	bool locked;	 // what a try-lock on another thread saw
} Shared;
DefineRef(Shared);

static void RunOnThreads(ThreadCode code, pointer context, int32 count) {
	ThreadRef running[workers];
	for (int32 i = 0; i < count; i++) {
		running[i] = threads.New(memory.System(), code, context, (ThreadOptions){});
		Check(running[i] != nil);
	}
	for (int32 i = 0; i < count; i++) {
		Check(threads.Wait(running[i]) == nil);
		threads.Delete(&running[i]);
	}
}

// ~~~~ Mutex

static error CountUnderTheMutex(pointer context) {
	SharedRef shared = context;
	for (int32 i = 0; i < rounds; i++) {
		locks.Lock(shared->mutex);
		shared->counter++;
		locks.Unlock(shared->mutex);
	}
	return nil;
}

static error TryTheMutex(pointer context) {
	SharedRef shared = context;
	shared->locked = locks.TryLock(shared->mutex);
	if (shared->locked) {
		locks.Unlock(shared->mutex);
	}
	return nil;
}

Test(cframework/concurrency/locks, AMutexKeepsACountExact) {
	Shared shared = {.mutex = locks.NewMutex(memory.System())};
	Check(shared.mutex != nil);
	RunOnThreads(CountUnderTheMutex, &shared, workers);
	Check(shared.counter == (uint64)workers * rounds);
	locks.DeleteMutex(&shared.mutex);
	Check(shared.mutex == nil);
	locks.DeleteMutex(&shared.mutex);	 // deleting nil does nothing
}

Test(cframework/concurrency/locks, TryLockFailsWhileAnotherThreadHoldsIt) {
	Shared shared = {.mutex = locks.NewMutex(memory.System())};
	locks.Lock(shared.mutex);
	RunOnThreads(TryTheMutex, &shared, 1);
	Check(!shared.locked);
	locks.Unlock(shared.mutex);
	RunOnThreads(TryTheMutex, &shared, 1);
	Check(shared.locked);
	Check(locks.TryLock(shared.mutex));
	locks.Unlock(shared.mutex);
	locks.DeleteMutex(&shared.mutex);
}

Test(cframework/concurrency/locks, MutexMistakesPanic) {
	MutexRef mutex = locks.NewMutex(memory.System());
#if defined(cframework_mode_debug)
	locks.Lock(mutex);
	CheckPanics("locking a mutex this thread already holds", locks.Lock(mutex));
	locks.Unlock(mutex);
	CheckPanics("unlocking a mutex this thread does not hold", locks.Unlock(mutex));
#endif
	locks.Lock(mutex);
	CheckPanics("deleting a locked mutex", locks.DeleteMutex(&mutex));
	locks.Unlock(mutex);
	locks.DeleteMutex(&mutex);
}

Test(cframework/concurrency/locks, NewMutexReportsOutOfMemory) {
	MemoryCheckRef check = memory.NewCheck(memory.System());
	memory.CheckFailAllocation(check, 1);
	Check(locks.NewMutex(memory.CheckAllocator(check)) == nil);
	memory.CheckFailAllocation(check, 1);
	Check(locks.NewCondition(memory.CheckAllocator(check)) == nil);
	memory.CheckFailAllocation(check, 1);
	Check(locks.NewGuarded(memory.CheckAllocator(check), sizeof(Stats)) == nil);
	Check(memory.CheckReport(check) == 0);
	memory.DeleteCheck(&check);
}

Test(cframework/concurrency/locks, AnArenaClosesItsLocks) {
	MemoryCheckRef check = memory.NewCheck(memory.System());
	ArenaRef arena = memory.NewArena(memory.CheckAllocator(check));
	Check(locks.NewMutex(memory.ArenaAllocator(arena)) != nil);
	Check(locks.NewCondition(memory.ArenaAllocator(arena)) != nil);
	Check(locks.NewGuarded(memory.ArenaAllocator(arena), sizeof(Stats)) != nil);
	MutexRef deletedFirst = locks.NewMutex(memory.ArenaAllocator(arena));
	locks.DeleteMutex(&deletedFirst);
	memory.DeleteArena(&arena);
	Check(memory.CheckReport(check) == 0);
	memory.DeleteCheck(&check);
}

// ~~~~ Guarded

static error CountUnderTheGuard(pointer context) {
	SharedRef shared = context;
	for (int32 i = 0; i < rounds; i++) {
		StatsRef stats = locks.LockGuarded(shared->stats);
		stats->BytesSent += 2;
		stats->Connections++;
		locks.UnlockGuarded(shared->stats, &stats);
	}
	return nil;
}

static error TryTheGuard(pointer context) {
	SharedRef shared = context;
	StatsRef stats = locks.TryLockGuarded(shared->stats);
	shared->locked = stats != nil;
	if (stats != nil) {
		locks.UnlockGuarded(shared->stats, &stats);
	}
	return nil;
}

Test(cframework/concurrency/locks, GuardedDataIsZeroedAndReachedOnlyThroughTheLock) {
	GuardedRef guarded = locks.NewGuarded(memory.System(), sizeof(Stats));
	Check(guarded != nil);
	StatsRef stats = locks.LockGuarded(guarded);
	Check(stats->BytesSent == 0 && stats->Connections == 0);
	stats->Connections = 3;
	locks.UnlockGuarded(guarded, &stats);
	Check(stats == nil);
	stats = locks.LockGuarded(guarded);
	Check(stats->Connections == 3);
	locks.UnlockGuarded(guarded, &stats);
	locks.DeleteGuarded(&guarded);
	Check(guarded == nil);
	locks.DeleteGuarded(&guarded);
}

Test(cframework/concurrency/locks, GuardedDataKeepsItsAlignment) {
	GuardedRef guarded = locks.NewGuarded(memory.System(), sizeof(Wide));
	WideRef wide = locks.LockGuarded(guarded);
	Check(((uintptr)wide & 63) == 0);
	Check(wide->Bytes[0] == 0 && wide->Bytes[63] == 0);
	locks.UnlockGuarded(guarded, &wide);
	locks.DeleteGuarded(&guarded);
}

Test(cframework/concurrency/locks, GuardedKeepsCountsExact) {
	Shared shared = {.stats = locks.NewGuarded(memory.System(), sizeof(Stats))};
	RunOnThreads(CountUnderTheGuard, &shared, workers);
	StatsRef stats = locks.LockGuarded(shared.stats);
	Check(stats->BytesSent == 2ULL * workers * rounds);
	Check(stats->Connections == workers * rounds);
	locks.UnlockGuarded(shared.stats, &stats);
	locks.DeleteGuarded(&shared.stats);
}

Test(cframework/concurrency/locks, TryLockGuardedGivesNilWhileHeld) {
	Shared shared = {.stats = locks.NewGuarded(memory.System(), sizeof(Stats))};
	StatsRef stats = locks.LockGuarded(shared.stats);
	RunOnThreads(TryTheGuard, &shared, 1);
	Check(!shared.locked);
	locks.UnlockGuarded(shared.stats, &stats);
	RunOnThreads(TryTheGuard, &shared, 1);
	Check(shared.locked);
	locks.DeleteGuarded(&shared.stats);
}

Test(cframework/concurrency/locks, GuardedMistakesPanic) {
	GuardedRef guarded = locks.NewGuarded(memory.System(), sizeof(Stats));
	Stats elsewhere = {};
	StatsRef stranger = &elsewhere;
	StatsRef stats = locks.LockGuarded(guarded);
	CheckPanics("data == guardedData(guarded)", locks.UnlockGuarded(guarded, &stranger));	// not this Guarded's data
	CheckPanics("data == guardedData(guarded)", locks.UnlockGuarded(guarded, stats));		// the data, not the variable
	CheckPanics("deleting a locked mutex", locks.DeleteGuarded(&guarded));
	locks.UnlockGuarded(guarded, &stats);
	CheckPanics("data == guardedData(guarded)", locks.UnlockGuarded(guarded, &stats));	// nil: unlocked twice
	locks.DeleteGuarded(&guarded);
}

// ~~~~ Condition

static error MakeReady(pointer context) {
	SharedRef shared = context;
	chrono.Sleep(10 * chrono.Millisecond);
	locks.Lock(shared->mutex);
	shared->ready = true;
	locks.Signal(shared->changed);
	locks.Unlock(shared->mutex);
	return nil;
}

static error WaitUntilReady(pointer context) {
	SharedRef shared = context;
	locks.Lock(shared->mutex);
	while (!shared->ready) {
		locks.Wait(shared->changed, shared->mutex);
	}
	shared->woken++;
	locks.Unlock(shared->mutex);
	return nil;
}

Test(cframework/concurrency/locks, AConditionWakesAWaiter) {
	Shared shared = {.mutex = locks.NewMutex(memory.System()), .changed = locks.NewCondition(memory.System())};
	Check(shared.changed != nil);
	ThreadRef maker = threads.New(memory.System(), MakeReady, &shared, (ThreadOptions){});
	locks.Lock(shared.mutex);
	while (!shared.ready) {
		locks.Wait(shared.changed, shared.mutex);
	}
	locks.Unlock(shared.mutex);
	Check(threads.Wait(maker) == nil);
	threads.Delete(&maker);
	locks.DeleteCondition(&shared.changed);
	Check(shared.changed == nil);
	locks.DeleteCondition(&shared.changed);
	locks.DeleteMutex(&shared.mutex);
}

Test(cframework/concurrency/locks, BroadcastWakesEveryWaiter) {
	Shared shared = {.mutex = locks.NewMutex(memory.System()), .changed = locks.NewCondition(memory.System())};
	ThreadRef running[workers];
	for (int32 i = 0; i < workers; i++) {
		running[i] = threads.New(memory.System(), WaitUntilReady, &shared, (ThreadOptions){});
	}
	chrono.Sleep(10 * chrono.Millisecond);
	locks.Lock(shared.mutex);
	shared.ready = true;
	locks.Broadcast(shared.changed);
	locks.Unlock(shared.mutex);
	for (int32 i = 0; i < workers; i++) {
		Check(threads.Wait(running[i]) == nil);
		threads.Delete(&running[i]);
	}
	Check(shared.woken == workers);
	locks.DeleteCondition(&shared.changed);
	locks.DeleteMutex(&shared.mutex);
}

Test(cframework/concurrency/locks, ConditionWaitsTimeOut) {
	MutexRef mutex = locks.NewMutex(memory.System());
	ConditionRef condition = locks.NewCondition(memory.System());
	locks.Lock(mutex);
	Instant started = chrono.Now();
	Check(locks.WaitTimeout(condition, mutex, 20 * chrono.Millisecond) == errors.Timeout);
	Duration waited = chrono.Since(started);
	Check(waited >= 20 * chrono.Millisecond);
	Check(waited < 2 * chrono.Second);
	started = chrono.Now();
	Check(locks.WaitTimeout(condition, mutex, 0) == errors.Timeout);
	Check(locks.WaitTimeout(condition, mutex, -1 * chrono.Second) == errors.Timeout);
	Check(chrono.Since(started) < 100 * chrono.Millisecond);
	Check(locks.TryLock(mutex) == false);  // still held after every timeout
	locks.Unlock(mutex);
	locks.DeleteCondition(&condition);
	locks.DeleteMutex(&mutex);
}

Test(cframework/concurrency/locks, ConditionWaitsEndWhenSignalled) {
	Shared shared = {.mutex = locks.NewMutex(memory.System()), .changed = locks.NewCondition(memory.System())};
	ThreadRef maker = threads.New(memory.System(), MakeReady, &shared, (ThreadOptions){});
	locks.Lock(shared.mutex);
	error err = nil;
	while (!shared.ready && err == nil) {
		err = locks.WaitTimeout(shared.changed, shared.mutex, 100 * chrono.Hour);	 // longer than one wait may take
	}
	locks.Unlock(shared.mutex);
	Check(err == nil);
	Check(threads.Wait(maker) == nil);
	threads.Delete(&maker);
	locks.DeleteCondition(&shared.changed);
	locks.DeleteMutex(&shared.mutex);
}

Test(cframework/concurrency/locks, WaitingWithoutTheMutexPanics) {
#if defined(cframework_mode_debug)
	MutexRef mutex = locks.NewMutex(memory.System());
	ConditionRef condition = locks.NewCondition(memory.System());
	CheckPanics("waiting on a condition without holding its mutex", locks.Wait(condition, mutex));
	locks.DeleteCondition(&condition);
	locks.DeleteMutex(&mutex);
#endif
}

// ~~~~ Once

static AtomicInt32 onceRuns;

static error StartOnce(void) {
	atomic.AddInt32(&onceRuns, 1);
	chrono.Sleep(20 * chrono.Millisecond);  // long enough for the other threads to arrive and wait
	return errors.NotSupported;
}

static Once started;

static error RunOnce(pointer context) {
	(void)context;
	return locks.RunOnce(&started, StartOnce) == errors.NotSupported ? nil : errors.Timeout;
}

Test(cframework/concurrency/locks, OnceRunsItsCodeOnceForEveryThread) {
	RunOnThreads(RunOnce, nil, workers);
	Check(atomic.LoadInt32(&onceRuns) == 1);
	Check(locks.RunOnce(&started, StartOnce) == errors.NotSupported);	 // later callers get the same error
	Check(atomic.LoadInt32(&onceRuns) == 1);
}

static error StartFine(void) { return nil; }

Test(cframework/concurrency/locks, OnceWorksAsAZeroedVariable) {
	Once once = {};
	Check(locks.RunOnce(&once, StartFine) == nil);
	Check(locks.RunOnce(&once, StartOnce) == nil);  // already done: the other code does not run
}
