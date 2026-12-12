// a part of a read-only array is read-only
#include <cframework/memory>
void Example(void);
void Example(void) {
	byte storage[4] = {};
	byteArrayMC readOnly = byteArrayView(NewArrayOf(byte, storage));
#ifndef cframework_negative_control
	byteArray head = part(readOnly, 0, 2);
#else
	byteArrayMC head = part(readOnly, 0, 2);
#endif
	(void)head;
}
