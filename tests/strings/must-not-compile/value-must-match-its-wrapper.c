// every value is checked against the wrapper that says its type
#include <cframework/strings>
void Example(StringBuilderRef builder, uint16 port);
void Example(StringBuilderRef builder, uint16 port) {
#ifndef cframework_negative_control
	strings.AppendFormat(builder, "port {}", FormatString(port));
#else
	strings.AppendFormat(builder, "port {}", FormatUint(port));
#endif
}
