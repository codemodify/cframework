// the format is a literal: text that came from outside can never become a format
#include <cframework/strings>
void Example(StringBuilderRef builder, charRefMC fromOutside);
void Example(StringBuilderRef builder, charRefMC fromOutside) {
#ifndef cframework_negative_control
	strings.AppendFormat(builder, fromOutside);
#else
	strings.AppendFormat(builder, "{}", FormatString((string){fromOutside, strlen(fromOutside)}));
#endif
}
