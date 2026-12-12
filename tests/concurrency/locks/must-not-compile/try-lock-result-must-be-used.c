// a try-lock whose result is ignored may go on without the lock
#include <cframework/concurrency/locks>
void Example(MutexRef mutex);
void Example(MutexRef mutex) {
#ifndef cframework_negative_control
	locks.TryLock(mutex);
	locks.Unlock(mutex);
#else
	if (locks.TryLock(mutex)) {
		locks.Unlock(mutex);
	}
#endif
}
