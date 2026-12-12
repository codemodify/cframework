#ifndef cframework_concurrency_locks_h
#define cframework_concurrency_locks_h

//
// cframework/concurrency/locks: low-level synchronisation for what channels do not cover.
// design.md section 12 ("Mutex", "Guarded", "Condition", "Once"); under-the-hood.md section 5.
//
//		GuardedRef stats = locks.NewGuarded(allocator, sizeof(Stats));	// a zeroed Stats that lives inside the lock
//		StatsRef s = locks.LockGuarded(stats);							// the only way to reach the Stats
//		s->BytesSent += sent;
//		locks.UnlockGuarded(stats, &s);									// unlocks and sets s to nil
//
// Locks are held briefly, never across a call that waits: inside a task that would block every task on the thread.
// Nothing here is recursive: locking twice from the same thread is a mistake, as in Go and Rust.
//

#include <cframework/concurrency/atomic>
#include <cframework/memory>
#include <cframework/types>

// ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~
// Mutex. In Debug, locking it twice from one thread and unlocking it from a thread that does not hold it panic;
// whenever checks are on, deleting it while it is locked panics.

typedef struct Mutex Mutex;	 // contents private to the implementation
DefineRef(Mutex);

MutexRef cframework_locks_NewMutex(AllocatorRef allocator);	// nil: out of memory
void cframework_locks_DeleteMutex(MutexRefRef mutex);		// sets the reference to nil; usable with Deferred
void cframework_locks_Lock(MutexRef mutex);
[[nodiscard]] bool cframework_locks_TryLock(MutexRef mutex);  // false: another thread holds it
void cframework_locks_Unlock(MutexRef mutex);

// ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~
// Guarded: data that can only be reached while its lock is held, as with Rust's Mutex<T>. The data and the lock
// are one allocation.

typedef struct Guarded Guarded;
DefineRef(Guarded);

// `size` zeroed bytes inside a lock, aligned to 64 (a cache line, enough for any type); nil: out of memory
GuardedRef cframework_locks_NewGuarded(AllocatorRef allocator, usize size);

// waits for the lock; returns the data
[[nodiscard]] pointer cframework_locks_LockGuarded(GuardedRef guarded);

// the data, or nil when another thread holds the lock
[[nodiscard]] pointer cframework_locks_TryLockGuarded(GuardedRef guarded);

// unlocks, and sets the caller's reference to the data (`&s`) to nil, so a late access fails at once instead of
// racing; checks the reference is this Guarded's data
void cframework_locks_UnlockGuarded(GuardedRef guarded, pointer reference);

void cframework_locks_DeleteGuarded(GuardedRefRef guarded);	// must be unlocked; sets the reference to nil

// ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~
// Condition. A wait can end without a signal on every OS, so waiting always happens in a loop that checks the real
// state. Timeouts use the monotonic clock.
//
//		locks.Lock(queue->mutex);
//		while (queue->length == 0) locks.Wait(queue->filled, queue->mutex);
//		...
//		locks.Unlock(queue->mutex);

typedef struct Condition Condition;
DefineRef(Condition);

ConditionRef cframework_locks_NewCondition(AllocatorRef allocator);	// nil: out of memory
void cframework_locks_DeleteCondition(ConditionRefRef condition);	// sets the reference to nil; usable with Deferred
void cframework_locks_Wait(ConditionRef condition, MutexRef mutex);	 // unlocks, waits, locks again

// nil or errors.Timeout; 0 or less returns errors.Timeout at once, still holding the lock. Very long waits may end early,
// as any wait can, and return nil.
[[nodiscard]] error cframework_locks_WaitTimeout(ConditionRef condition, MutexRef mutex, Duration timeout);

void cframework_locks_Signal(ConditionRef condition);	  // wakes one waiter
void cframework_locks_Broadcast(ConditionRef condition);  // wakes all waiters

// ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~
// Once: the zero value is ready, so a plain variable works; no allocator.
//
//		static Once socketsReady;
//		error err = locks.RunOnce(&socketsReady, StartSockets);	// the first caller runs it; the others wait, then all
//															// return the same error

typedef error (*OnceCode)(void);

typedef struct {
	AtomicUint32 state;	 // 0: not run, 1: running, 2: done
	error result;
} Once;
DefineRef(Once);

[[nodiscard]] error cframework_locks_RunOnce(OnceRef once, OnceCode code);

// ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~
// The package: cframework_locks_<Name> above is called or read as locks.<Name>. The table is constant, so an
// optimised build calls the functions directly and folds the constants.

typedef struct {
	typeof(cframework_locks_NewMutex)* NewMutex;
	typeof(cframework_locks_DeleteMutex)* DeleteMutex;
	typeof(cframework_locks_Lock)* Lock;
	typeof(cframework_locks_TryLock)* TryLock cframeworkMustUse;
	typeof(cframework_locks_Unlock)* Unlock;
	typeof(cframework_locks_NewGuarded)* NewGuarded;
	typeof(cframework_locks_LockGuarded)* LockGuarded cframeworkMustUse;
	typeof(cframework_locks_TryLockGuarded)* TryLockGuarded cframeworkMustUse;
	typeof(cframework_locks_UnlockGuarded)* UnlockGuarded;
	typeof(cframework_locks_DeleteGuarded)* DeleteGuarded;
	typeof(cframework_locks_NewCondition)* NewCondition;
	typeof(cframework_locks_DeleteCondition)* DeleteCondition;
	typeof(cframework_locks_Wait)* Wait;
	typeof(cframework_locks_WaitTimeout)* WaitTimeout cframeworkMustUse;
	typeof(cframework_locks_Signal)* Signal;
	typeof(cframework_locks_Broadcast)* Broadcast;
	typeof(cframework_locks_RunOnce)* RunOnce cframeworkMustUse;
} cframeworkLocksPackage;

[[maybe_unused]] static cframeworkLocksPackage const locks = {
	.NewMutex = cframework_locks_NewMutex,
	.DeleteMutex = cframework_locks_DeleteMutex,
	.Lock = cframework_locks_Lock,
	.TryLock = cframework_locks_TryLock,
	.Unlock = cframework_locks_Unlock,
	.NewGuarded = cframework_locks_NewGuarded,
	.LockGuarded = cframework_locks_LockGuarded,
	.TryLockGuarded = cframework_locks_TryLockGuarded,
	.UnlockGuarded = cframework_locks_UnlockGuarded,
	.DeleteGuarded = cframework_locks_DeleteGuarded,
	.NewCondition = cframework_locks_NewCondition,
	.DeleteCondition = cframework_locks_DeleteCondition,
	.Wait = cframework_locks_Wait,
	.WaitTimeout = cframework_locks_WaitTimeout,
	.Signal = cframework_locks_Signal,
	.Broadcast = cframework_locks_Broadcast,
	.RunOnce = cframework_locks_RunOnce,
};

#endif
