// read-only values never become writable
#include <cframework/types>
void Example(void);
void Example(void) {
	byte storage[4] = {};
	byteArrayMC readOnly = {storage, 4};
#ifndef cframework_negative_control
	byteArray writable = readOnly;
	(void)writable;
#endif
	(void)readOnly;
}
