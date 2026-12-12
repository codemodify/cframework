// MC: the values can't change, through the array or through an element
#include <cframework/memory>
void Example(void);
void Example(void) {
	byte storage[4] = {};
	byteArrayMC values = byteArrayView(NewArrayOf(byte, storage));
#ifndef cframework_negative_control
	at(values, 0) = 1;
#endif
	(void)values;
}
