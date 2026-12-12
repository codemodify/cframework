// a parse can fail: its error cannot be ignored, through the package's table too
#include <cframework/strconv>
#include <cframework/strings>
int64 Example(string text);
int64 Example(string text) {
	int64 value = 0;
#ifndef cframework_negative_control
	strconv.ParseInt(text, &value);
#else
	if (strconv.ParseInt(text, &value) != nil) {
		return -1;
	}
#endif
	return value;
}
