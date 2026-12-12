// POSIX clocks, mutex types and condition clocks need more than strict C99 shows; macOS hides its relative-timeout
// wait behind its own switch. Asked for before any system header.
#define _POSIX_C_SOURCE 200809L
#define _DARWIN_C_SOURCE

#include <cframework/chrono>
#include <cframework/concurrency/locks>
#include <cframework/memory>

#include <stdckdint.h>  // checked arithmetic: a size that would overflow is caught, not wrapped

#if defined(cframework_os_unix)

#include <errno.h>
#include <pthread.h>
#include <time.h>

// Mutex and Guarded are pthread mutexes; Debug makes them error-checking, so the mistakes pthread can see come back
// as errors and turn into panics. Every object registers a cleanup with its allocator: on some systems (FreeBSD)
// a pthread object owns memory of its own, which an arena must give back.

// ~~~~ the lock under Mutex and Guarded

static bool lockStart(pthread_mutex_t* lock) {
#if defined(cframework_mode_debug)
	pthread_mutexattr_t attributes;
	if (pthread_mutexattr_init(&attributes) != 0) {
		return false;
	}
	bool started = pthread_mutexattr_settype(&attributes, PTHREAD_MUTEX_ERRORCHECK) == 0 && pthread_mutex_init(lock, &attributes) == 0;
	pthread_mutexattr_destroy(&attributes);
	return started;
#else
	return pthread_mutex_init(lock, nil) == 0;
#endif
}

static void lockTake(pthread_mutex_t* lock) {
	int status = pthread_mutex_lock(lock);
	if (status == EDEADLK) {
		Panic("locking a mutex this thread already holds");
	}
	Ensure(status == 0);
}

static bool lockTryTake(pthread_mutex_t* lock) {
	int status = pthread_mutex_trylock(lock);
	Ensure(status == 0 || status == EBUSY);
	return status == 0;
}

static void lockGive(pthread_mutex_t* lock) {
	int status = pthread_mutex_unlock(lock);
	if (status == EPERM) {
		Panic("unlocking a mutex this thread does not hold");
	}
	Ensure(status == 0);
}

// destroying a locked pthread mutex is undefined behaviour; the check costs one try-lock
static void lockStop(pthread_mutex_t* lock) {
#if cframeworkChecks
	if (pthread_mutex_trylock(lock) != 0) {
		Panic("deleting a locked mutex");
	}
	pthread_mutex_unlock(lock);
#endif
	pthread_mutex_destroy(lock);
}

// ~~~~ Mutex

struct Mutex {
	pthread_mutex_t lock;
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
	if (!lockStart(&mutex->lock)) {
		cframeworkFree(allocator, mutex, 1, sizeof(Mutex), alignof(Mutex), cframeworkAllocationHere);
		return nil;
	}
	if (memory.AddCleanup(allocator, mutexCleanup, mutex, &mutex->cleanup) != nil) {
		lockStop(&mutex->lock);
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
	pthread_mutex_t lock;
	AllocatorRef allocator;
	pointer cleanup;
	usize size;		  // of the data
	usize offset;	  // where the data starts
	usize alignment;  // of the whole allocation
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
	if (!lockStart(&guarded->lock)) {
		cframeworkFree(allocator, guarded, 1, offset + size, whole, site);
		return nil;
	}
	if (memory.AddCleanup(allocator, guardedCleanup, guarded, &guarded->cleanup) != nil) {
		lockStop(&guarded->lock);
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

// ~~~~ Condition: on the monotonic clock, so changing the system time does not stretch or cut a wait. macOS has
// no clock choice for conditions; it has a wait with a relative timeout instead.

struct Condition {
	pthread_cond_t condition;
	AllocatorRef allocator;
	pointer cleanup;
};

// at most a day per wait, so the deadline's seconds always fit a 32-bit time_t
static Duration const conditionLongestWait = 24 * chrono.Hour;

static bool conditionStart(pthread_cond_t* condition) {
#if defined(cframework_os_darwin)
	return pthread_cond_init(condition, nil) == 0;
#else
	pthread_condattr_t attributes;
	if (pthread_condattr_init(&attributes) != 0) {
		return false;
	}
	bool started = pthread_condattr_setclock(&attributes, CLOCK_MONOTONIC) == 0 && pthread_cond_init(condition, &attributes) == 0;
	pthread_condattr_destroy(&attributes);
	return started;
#endif
}

static void conditionCleanup(pointer object) {
	ConditionRef condition = object;
	pthread_cond_destroy(&condition->condition);
}

ConditionRef cframework_locks_NewCondition(AllocatorRef allocator) {
	Ensure(allocator != nil);
	ConditionRef condition = cframeworkAllocate(allocator, 1, sizeof(Condition), alignof(Condition), cframeworkAllocationHere);
	if (condition == nil) {
		return nil;
	}
	if (!conditionStart(&condition->condition)) {
		cframeworkFree(allocator, condition, 1, sizeof(Condition), alignof(Condition), cframeworkAllocationHere);
		return nil;
	}
	if (memory.AddCleanup(allocator, conditionCleanup, condition, &condition->cleanup) != nil) {
		pthread_cond_destroy(&condition->condition);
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
	pthread_cond_destroy(&deleting->condition);
	memory.RemoveCleanup(deleting->allocator, deleting->cleanup);
	cframeworkFree(deleting->allocator, deleting, 1, sizeof(Condition), alignof(Condition), cframeworkAllocationHere);
	*condition = nil;
}

static void conditionChecked(int status) {
	if (status == EPERM) {
		Panic("waiting on a condition without holding its mutex");
	}
	Ensure(status == 0);
}

void cframework_locks_Wait(ConditionRef condition, MutexRef mutex) {
	Ensure(condition != nil);
	Ensure(mutex != nil);
	conditionChecked(pthread_cond_wait(&condition->condition, &mutex->lock));
}

error cframework_locks_WaitTimeout(ConditionRef condition, MutexRef mutex, Duration timeout) {
	Ensure(condition != nil);
	Ensure(mutex != nil);
	if (timeout <= 0) {
		return errors.Timeout;
	}
	bool shortened = timeout > conditionLongestWait;
	Duration wait = shortened ? conditionLongestWait : timeout;
	int status;
#if defined(cframework_os_darwin)
	struct timespec relative = {(time_t)(wait / chrono.Second), (long)(wait % chrono.Second)};
	status = pthread_cond_timedwait_relative_np(&condition->condition, &mutex->lock, &relative);
#else
	struct timespec deadline;
	if (clock_gettime(CLOCK_MONOTONIC, &deadline) != 0) {
		Panic("clock_gettime failed");	// only possible for a clock the OS does not have: a broken build
	}
	deadline.tv_sec += (time_t)(wait / chrono.Second);
	deadline.tv_nsec += (long)(wait % chrono.Second);
	if (deadline.tv_nsec >= chrono.Second) {
		deadline.tv_sec++;
		deadline.tv_nsec -= chrono.Second;
	}
	status = pthread_cond_timedwait(&condition->condition, &mutex->lock, &deadline);
#endif
	if (status == ETIMEDOUT) {
		return shortened ? nil : errors.Timeout;  // a shortened wait ends like any early wake-up
	}
	conditionChecked(status);
	return nil;
}

void cframework_locks_Signal(ConditionRef condition) {
	Ensure(condition != nil);
	pthread_cond_signal(&condition->condition);
}

void cframework_locks_Broadcast(ConditionRef condition) {
	Ensure(condition != nil);
	pthread_cond_broadcast(&condition->condition);
}

// ~~~~ Once: pthread_once cannot be used, since its initial value is not zero on macOS. A small state machine
// instead: done is one atomic read; the first caller runs the code outside any lock, the others wait on one
// process-wide condition, which is rare and short.

static pthread_mutex_t onceLock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t onceDone = PTHREAD_COND_INITIALIZER;

enum { onceNotRun = 0, onceRunning = 1, onceFinished = 2 };

error cframework_locks_RunOnce(OnceRef once, OnceCode code) {
	Ensure(once != nil);
	Ensure(code != nil);
	if (atomic.LoadUint32(&once->state) == onceFinished) {
		return once->result;  // written before the state, which every operation orders
	}
	pthread_mutex_lock(&onceLock);
	while (atomic.LoadUint32(&once->state) == onceRunning) {
		pthread_cond_wait(&onceDone, &onceLock);
	}
	if (atomic.LoadUint32(&once->state) == onceFinished) {
		pthread_mutex_unlock(&onceLock);
		return once->result;
	}
	atomic.StoreUint32(&once->state, onceRunning);
	pthread_mutex_unlock(&onceLock);

	error result = code();

	pthread_mutex_lock(&onceLock);
	once->result = result;
	atomic.StoreUint32(&once->state, onceFinished);
	pthread_cond_broadcast(&onceDone);
	pthread_mutex_unlock(&onceLock);
	return result;
}

#endif
