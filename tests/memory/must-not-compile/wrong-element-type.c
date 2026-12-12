// the built-ins keep the element type: a part of a uint32 array is not a byte array
#include <cframework/memory>
void Example(void);
void Example(void) {
	uint32 storage[4] = {};
	uint32Array values = NewArrayOf(uint32, storage);
#ifndef cframework_negative_control
	byteArray half = part(values, 0, 2);
#else
	uint32Array half = part(values, 0, 2);
#endif
	(void)half;
}
