// a Deferred cleanup must take the address of the variable's own type
#include <cframework/types>
static void DeleteBytes(byteRefRef bytes) { *bytes = nil; }
void Example(void);
void Example(void) {
	int32 value = 1;
#ifndef cframework_negative_control
	Deferred(DeleteBytes) int32Ref counter = &value;
	(void)counter;
#else
	byte storage = 0;
	Deferred(DeleteBytes) byteRef bytes = &storage;
	(void)bytes;
	(void)value;
#endif
}
