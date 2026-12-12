// an array cannot grow: append takes a list
#include <cframework/memory>
void Example(stringListRef names, stringArray fixed);
void Example(stringListRef names, stringArray fixed) {
#ifndef cframework_negative_control
	(void)!append(&fixed, NewStringOf("relay"));
#else
	(void)!append(names, NewStringOf("relay"));
#endif
	(void)names, (void)fixed;
}
