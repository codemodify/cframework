// static_assert stops the build when the condition is false
#include <cframework/types>
#ifndef cframework_negative_control
static_assert(sizeof(int32) == 8);
#else
static_assert(sizeof(int32) == 4);
#endif
