// an atomic cannot be changed with plain arithmetic, which would not be atomic
#include <cframework/concurrency/atomic>
uint64 Example(AtomicUint64Ref sent);
uint64 Example(AtomicUint64Ref sent) {
#ifndef cframework_negative_control
	*sent += 1;
	return 0;
#else
	return atomic.AddUint64(sent, 1);
#endif
}
