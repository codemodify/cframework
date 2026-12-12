// a deadline cannot be measured against the wall clock
#include <cframework/chrono>
Duration Example(void);
Duration Example(void) {
#ifndef cframework_negative_control
	return chrono.Until(chrono.WallNow());
#else
	return chrono.Until(chrono.Now());
#endif
}
