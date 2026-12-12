// a plain integer passed to an atomic operation does not compile: only the Atomic types are atomic
#include <cframework/concurrency/atomic>
uint64 Example(uint64Ref sent, AtomicUint64Ref counter);
uint64 Example(uint64Ref sent, AtomicUint64Ref counter) {
#ifndef cframework_negative_control
	(void)counter;
	return atomic.AddUint64(sent, 1);
#else
	(void)sent;
	return atomic.AddUint64(counter, 1);
#endif
}
