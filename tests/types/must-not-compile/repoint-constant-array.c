// CM: the array can't be pointed somewhere else
#include <cframework/types>
void Example(void);
void Example(void) {
	byte first[4] = {};
	byte second[4] = {};
	byteArrayCM fixed = NewArrayOf(byte, first);
	byteArray other = NewArrayOf(byte, second);
#ifndef cframework_negative_control
	fixed = other;
#endif
	(void)fixed;
	(void)other;
}
