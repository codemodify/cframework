// an array copy can't write into read-only values
#include <cframework/memory>
void Example(void);
void Example(void) {
	byte from[4] = {};
	byte to[4] = {};
	byteArrayMC destination = byteArrayView(NewArrayOf(byte, to));
	byteArray source = NewArrayOf(byte, from);
#ifndef cframework_negative_control
	(void)byteArrayCopy(destination, byteArrayView(source));
#else
	(void)byteArrayCopy(NewArrayOf(byte, to), byteArrayView(source));
#endif
	(void)destination;
}
