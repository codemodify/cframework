// MC: the value can't change through the reference
#include <cframework/types>
void Example(void);
void Example(void) {
	int32 value = 1;
	int32RefMC readOnly = &value;
#ifndef cframework_negative_control
	*readOnly = 2;
#endif
	(void)readOnly;
}
