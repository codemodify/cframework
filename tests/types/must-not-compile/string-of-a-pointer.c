// NewStringOf needs a literal; a pointer would make its length silently wrong
#include <cframework/types>
void Example(charRefMC text);
void Example(charRefMC text) {
#ifndef cframework_negative_control
	string name = NewStringOf(text);
#else
	string name = NewStringOf("remote");
#endif
	(void)name;
	(void)text;
}
