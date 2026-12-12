#define WIN32_LEAN_AND_MEAN

#include <cframework/concurrency/atomic>

#if defined(cframework_os_windows) && defined(cframeworkAtomicLocks)

#include <windows.h>

// The lock table, as on unix: 64 SRW locks, chosen by address. SRWLOCK_INIT is zero, so they work from the start.

enum { atomicLockCount = 64 };

static SRWLOCK atomicLocks[atomicLockCount];

static SRWLOCK* atomicLockFor(pointer address) {
	uintptr bits = (uintptr)address;
	return &atomicLocks[(bits >> 3 ^ bits >> 9) % atomicLockCount];
}

void cframeworkAtomicLock(pointer address) { AcquireSRWLockExclusive(atomicLockFor(address)); }

void cframeworkAtomicUnlock(pointer address) { ReleaseSRWLockExclusive(atomicLockFor(address)); }

#endif
