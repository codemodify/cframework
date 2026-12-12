// append's error is used, as every error is
#include <cframework/memory>
void Example(stringListRef names);
void Example(stringListRef names) {
#ifndef cframework_negative_control
	append(names, NewStringOf("relay"));
#else
	(void)!append(names, NewStringOf("relay"));
#endif
}
