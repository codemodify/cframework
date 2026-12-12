#define WIN32_LEAN_AND_MEAN

#include <cframework/chrono>
#include <cframework/concurrency/locks>
#include <cframework/memory>

#include <stdckdint.h>  // checked arithmetic: a size that would overflow is caught, not wrapped

#if defined(cframework_os_windows)

#include <windows.h>

// Mutex and Guarded are SRW locks: smaller and faster than critical sections, and not recursive, as cframework's
// mutexes are not. An SRW lock checks nothing itself, so Debug records the owning thread to make the checks unix's
// error-checking mutexes make. Nothing here needs freeing by the OS; the cleanups are there for the checks.

// ~~~~ the lock under Mutex and Guarded

typedef struct {
	SRWLOCK srw;
#if defined(cframework_mode_debug)
	AtomicUint32 owner;	 // the holding thread's id; 0 is no thread's
#endif
} Lock;

static void lockStart(Lock* lock) { InitializeSRWLock(&lock->srw); }

static void lockOwned(Lock* lock) {
#if defined(cframework_mode_debug)
	atomic.StoreUint32(&lock->owner, (uint32)GetCurrentThreadId());
#else
	(void)lock;
#endif
}

static void lockTake(Lock* lock) {
#if defined(cframework_mode_debug)
	if (atomic.LoadUint32(&lock->owner) == (uint32)GetCurrentThreadId()) {
		Panic("locking a mutex this thread already holds");
	}
#endif
	AcquireSRWLockExclusive(&lock->srw);
	lockOwned(lock);
}

static bool lockTryTake(Lock* lock) {
	if (!TryAcquireSRWLockExclusive(&lock->srw)) {
		return false;
	}
	lockOwned(lock);
	return true;
}

// the owner check, before giving the lock up or waiting with it
static void lockDisown(Lock* lock, char const* mistake) {
#if defined(cframework_mode_debug)
	if (atomic.LoadUint32(&lock->owner) != (uint32)GetCurrentThreadId()) {
		cframeworkPanic((string){mistake, strlen(mistake)}, cframeworkHere);
	}
	atomic.StoreUint32(&lock->owner, 0);
#else
	(void)lock;
	(void)mistake;
#endif
}

static void lockGive(Lock* lock) {
	lockDisown(lock, "unlocking a mutex this thread does not hold");
	ReleaseSRWLockExclusive(&lock->srw);
}

static void lockStop(Lock* lock) {
#if cframeworkChecks
	if (!TryAcquireSRWLockExclusive(&lock->srw)) {
		Panic("deleting a locked mutex");
	}
	ReleaseSRWLockExclusive(&lock->srw);
#else
	(void)lock;
#endif
}

// ~~~~ Mutex

struct Mutex {
	Lock lock;
	AllocatorRef allocator;
	pointer cleanup;
};

static void mutexCleanup(pointer object) {
	MutexRef mutex = object;
	lockStop(&mutex->lock);
}

MutexRef cframework_locks_NewMutex(AllocatorRef allocator) {
	Ensure(allocator != nil);
	MutexRef mutex = cframeworkAllocate(allocator, 1, sizeof(Mutex), alignof(Mutex), cframeworkAllocationHere);
	if (mutex == nil) {
		return nil;
	}
	lockStart(&mutex->lock);
	if (memory.AddCleanup(allocator, mutexCleanup, mutex, &mutex->cleanup) != nil) {
		cframeworkFree(allocator, mutex, 1, sizeof(Mutex), alignof(Mutex), cframeworkAllocationHere);
		return nil;
	}
	mutex->allocator = allocator;
	return mutex;
}

void cframework_locks_DeleteMutex(MutexRefRef mutex) {
	Ensure(mutex != nil);
	MutexRef deleting = *mutex;
	if (deleting == nil) {
		return;
	}
	lockStop(&deleting->lock);
	memory.RemoveCleanup(deleting->allocator, deleting->cleanup);
	cframeworkFree(deleting->allocator, deleting, 1, sizeof(Mutex), alignof(Mutex), cframeworkAllocationHere);
	*mutex = nil;
}

void cframework_locks_Lock(MutexRef mutex) {
	Ensure(mutex != nil);
	lockTake(&mutex->lock);
}

bool cframework_locks_TryLock(MutexRef mutex) {
	Ensure(mutex != nil);
	return lockTryTake(&mutex->lock);
}

void cframework_locks_Unlock(MutexRef mutex) {
	Ensure(mutex != nil);
	lockGive(&mutex->lock);
}

// ~~~~ Guarded: [ Guarded | padding to the data's alignment | the data ]

struct Guarded {
	Lock lock;
	AllocatorRef allocator;
	pointer cleanup;
	usize size;
	usize offset;
	usize alignment;
};

static pointer guardedData(GuardedRef guarded) { return (byteRef)guarded + guarded->offset; }

static void guardedCleanup(pointer object) {
	GuardedRef guarded = object;
	lockStop(&guarded->lock);
}

GuardedRef cframework_locks_NewGuarded(AllocatorRef allocator, usize size) {
	Ensure(allocator != nil);
	usize alignment = 64;  // a cache line: right for any type short of page-aligned data, and shared with no neighbour
	AllocationSiteRefMC site = cframeworkPackageSite("locks.NewGuarded");
	usize whole = alignment > alignof(Guarded) ? alignment : alignof(Guarded);
	usize offset = (sizeof(Guarded) + alignment - 1) / alignment * alignment;
	usize total;
	if (ckd_add(&total, offset, size)) {
		return nil;
	}
	GuardedRef guarded = cframeworkAllocate(allocator, 1, total, whole, site);
	if (guarded == nil) {
		return nil;
	}
	guarded->allocator = allocator;
	guarded->size = size;
	guarded->offset = offset;
	guarded->alignment = whole;
	lockStart(&guarded->lock);
	if (memory.AddCleanup(allocator, guardedCleanup, guarded, &guarded->cleanup) != nil) {
		cframeworkFree(allocator, guarded, 1, offset + size, whole, site);
		return nil;
	}
	return guarded;
}

pointer cframework_locks_LockGuarded(GuardedRef guarded) {
	Ensure(guarded != nil);
	lockTake(&guarded->lock);
	return guardedData(guarded);
}

pointer cframework_locks_TryLockGuarded(GuardedRef guarded) {
	Ensure(guarded != nil);
	if (!lockTryTake(&guarded->lock)) {
		return nil;
	}
	return guardedData(guarded);
}

// the reference is the caller's variable, of whatever reference type: read and cleared with memcpy
void cframework_locks_UnlockGuarded(GuardedRef guarded, pointer reference) {
	Ensure(guarded != nil && reference != nil);
	pointer data;
	memcpy(&data, reference, sizeof(data));
	Ensure(data == guardedData(guarded));	 // nil: unlocked twice; anything else: another Guarded's data
	pointer const nothing = nil;
	memcpy(reference, &nothing, sizeof(nothing));
	lockGive(&guarded->lock);
}

void cframework_locks_DeleteGuarded(GuardedRefRef guarded) {
	Ensure(guarded != nil);
	GuardedRef deleting = *guarded;
	if (deleting == nil) {
		return;
	}
	lockStop(&deleting->lock);
	memory.RemoveCleanup(deleting->allocator, deleting->cleanup);
	cframeworkFree(deleting->allocator, deleting, 1, deleting->offset + deleting->size, deleting->alignment,
				cframeworkPackageSite("locks.DeleteGuarded"));
	*guarded = nil;
}

// ~~~~ Condition: a condition variable over the mutex's SRW lock. Timeouts are relative, on the monotonic clock.

struct Condition {
	CONDITION_VARIABLE variable;
	AllocatorRef allocator;
	pointer cleanup;
};

static Duration const conditionLongestWait = 24 * chrono.Hour;

static void conditionCleanup(pointer object) { (void)object; }

ConditionRef cframework_locks_NewCondition(AllocatorRef allocator) {
	Ensure(allocator != nil);
	ConditionRef condition = cframeworkAllocate(allocator, 1, sizeof(Condition), alignof(Condition), cframeworkAllocationHere);
	if (condition == nil) {
		return nil;
	}
	InitializeConditionVariable(&condition->variable);
	if (memory.AddCleanup(allocator, conditionCleanup, condition, &condition->cleanup) != nil) {
		cframeworkFree(allocator, condition, 1, sizeof(Condition), alignof(Condition), cframeworkAllocationHere);
		return nil;
	}
	condition->allocator = allocator;
	return condition;
}

void cframework_locks_DeleteCondition(ConditionRefRef condition) {
	Ensure(condition != nil);
	ConditionRef deleting = *condition;
	if (deleting == nil) {
		return;
	}
	memory.RemoveCleanup(deleting->allocator, deleting->cleanup);
	cframeworkFree(deleting->allocator, deleting, 1, sizeof(Condition), alignof(Condition), cframeworkAllocationHere);
	*condition = nil;
}

// false when the wait timed out
static bool conditionSleep(ConditionRef condition, MutexRef mutex, DWORD milliseconds) {
	lockDisown(&mutex->lock, "waiting on a condition without holding its mutex");
	BOOL woken = SleepConditionVariableSRW(&condition->variable, &mutex->lock.srw, milliseconds, 0);
	DWORD failure = woken ? 0 : GetLastError();
	lockOwned(&mutex->lock);
	Ensure(woken || failure == ERROR_TIMEOUT);
	return woken;
}

void cframework_locks_Wait(ConditionRef condition, MutexRef mutex) {
	Ensure(condition != nil);
	Ensure(mutex != nil);
	conditionSleep(condition, mutex, INFINITE);
}

// the performance counter, in nanoseconds since an arbitrary start
static int64 conditionNow(void) {
	static LARGE_INTEGER frequency;
	if (frequency.QuadPart == 0) {
		QueryPerformanceFrequency(&frequency);
	}
	LARGE_INTEGER counter;
	QueryPerformanceCounter(&counter);
	return counter.QuadPart / frequency.QuadPart * chrono.Second + counter.QuadPart % frequency.QuadPart * chrono.Second / frequency.QuadPart;
}

// Windows' timeouts follow the system's clock tick and can end a wait a little early; errors.Timeout must mean the time
// has passed, so the time is measured and what is left is waited again
error cframework_locks_WaitTimeout(ConditionRef condition, MutexRef mutex, Duration timeout) {
	Ensure(condition != nil);
	Ensure(mutex != nil);
	if (timeout <= 0) {
		return errors.Timeout;
	}
	bool shortened = timeout > conditionLongestWait;
	Duration wait = shortened ? conditionLongestWait : timeout;
	int64 deadline = conditionNow() + wait;
	for (;;) {
		Duration left = deadline - conditionNow();
		if (left <= 0) {
			return shortened ? nil : errors.Timeout;
		}
		DWORD milliseconds = (DWORD)((left + chrono.Millisecond - 1) / chrono.Millisecond);  // at least the time left
		if (conditionSleep(condition, mutex, milliseconds)) {
			return nil;
		}
	}
}

void cframework_locks_Signal(ConditionRef condition) {
	Ensure(condition != nil);
	WakeConditionVariable(&condition->variable);
}

void cframework_locks_Broadcast(ConditionRef condition) {
	Ensure(condition != nil);
	WakeAllConditionVariable(&condition->variable);
}

// ~~~~ Once: the same small state machine as unix, on one process-wide SRW lock and condition variable, which
// both start as zero

static SRWLOCK onceLock = SRWLOCK_INIT;
static CONDITION_VARIABLE onceDone = CONDITION_VARIABLE_INIT;

enum { onceNotRun = 0, onceRunning = 1, onceFinished = 2 };

error cframework_locks_RunOnce(OnceRef once, OnceCode code) {
	Ensure(once != nil);
	Ensure(code != nil);
	if (atomic.LoadUint32(&once->state) == onceFinished) {
		return once->result;
	}
	AcquireSRWLockExclusive(&onceLock);
	while (atomic.LoadUint32(&once->state) == onceRunning) {
		SleepConditionVariableSRW(&onceDone, &onceLock, INFINITE, 0);
	}
	if (atomic.LoadUint32(&once->state) == onceFinished) {
		ReleaseSRWLockExclusive(&onceLock);
		return once->result;
	}
	atomic.StoreUint32(&once->state, onceRunning);
	ReleaseSRWLockExclusive(&onceLock);

	error result = code();

	AcquireSRWLockExclusive(&onceLock);
	once->result = result;
	atomic.StoreUint32(&once->state, onceFinished);
	WakeAllConditionVariable(&onceDone);
	ReleaseSRWLockExclusive(&onceLock);
	return result;
}

#endif
