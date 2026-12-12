#include <cframework/concurrency/atomic>

#if defined(cframework_os_unix) && defined(cframeworkAtomicLocks)

#include <pthread.h>

// For sizes the CPU cannot handle without a lock, and compilers without atomic builtins: 64 locks, chosen by
// address, so unrelated atomics rarely share one. Statically initialized, so they work from the first call, before
// anything is set up.

enum { atomicLockCount = 64 };

#define atomicLockInitializer PTHREAD_MUTEX_INITIALIZER
#define atomicEight atomicLockInitializer, atomicLockInitializer, atomicLockInitializer, atomicLockInitializer, \
					atomicLockInitializer, atomicLockInitializer, atomicLockInitializer, atomicLockInitializer

static pthread_mutex_t atomicLocks[atomicLockCount] = {atomicEight, atomicEight, atomicEight, atomicEight,
													   atomicEight, atomicEight, atomicEight, atomicEight};

static pthread_mutex_t* atomicLockFor(pointer address) {
	uintptr bits = (uintptr)address;
	return &atomicLocks[(bits >> 3 ^ bits >> 9) % atomicLockCount];
}

void cframeworkAtomicLock(pointer address) { pthread_mutex_lock(atomicLockFor(address)); }

void cframeworkAtomicUnlock(pointer address) { pthread_mutex_unlock(atomicLockFor(address)); }

#endif
