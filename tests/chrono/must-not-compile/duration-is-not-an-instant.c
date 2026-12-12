// a Duration where an Instant belongs does not compile
#include <cframework/chrono>
Duration Example(Instant start);
Duration Example(Instant start) {
#ifndef cframework_negative_control
	return chrono.Since(5 * chrono.Second);
#else
	return chrono.Since(start);
#endif
}
