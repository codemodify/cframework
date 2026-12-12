// NewArrayOf needs a real array; a pointer would make its length silently wrong
#include <cframework/types>
void Example(byteRef bytes);
void Example(byteRef bytes) {
	byte storage[4] = {};
#ifndef cframework_negative_control
	byteArray all = NewArrayOf(byte, bytes);
#else
	byteArray all = NewArrayOf(byte, storage);
#endif
	(void)all;
	(void)bytes;
}
