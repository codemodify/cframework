// expect exit: 0
// expect stderr (debug): leak: 8 bytes allocated at
// expect stderr (debug): reports-leaks.c:8 in Main
#include <cframework/runtime>

error Main() {
	AllocatorRef allocator = runtime.Allocator();
	uint64Ref forgotten = NewValue(allocator, uint64);
	(void)forgotten;
	return nil;
}
