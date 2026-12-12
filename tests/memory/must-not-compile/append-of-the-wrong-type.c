// append converts as an assignment does: a string is not a number
#include <cframework/memory>
DefineArrayFunctions(uint32);
void Example(uint32ListRef ports);
void Example(uint32ListRef ports) {
#ifndef cframework_negative_control
	(void)!append(ports, NewStringOf("22"));
#else
	(void)!append(ports, 22);
#endif
}
