// a part of a list is a part of its elements, which are an array
#include <cframework/memory>
void Example(stringListRef names);
void Example(stringListRef names) {
#ifndef cframework_negative_control
	auto first = part(*names, 0, 1);
#else
	auto first = part(stringListArray(names), 0, 1);
#endif
	(void)first;
}
