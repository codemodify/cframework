//
// Step 2 of 10: printing values.
//
// printf trusts you to match each % with a value of the right type; get one wrong and the behaviour is undefined.
// cframework writes {} in the text and wraps each value in a function that names its type, which the compiler checks:
//
//		printf("port %d of %s\n", port, name);
//		os.WriteStdout(strings.Format("port {} of {}\n", FormatInt(port), FormatString(name)));
//
// A count of {} that does not match the values is a mistake in the program, and stops it with a message.
//
// Numbers have exact names: int32, uint64, float64, and usize for sizes and counts (C's size_t).
//
// strings.Format puts the line in 1 KB on the stack, so nothing is allocated, and os.WriteStdout writes it in one
// call. Its error may be ignored, as Go programs ignore fmt.Println's: the only error cframework lets a program drop
// (step 4 is about errors).
//
//		brick build && output/linux-amd64-debug/02-printing
//

#include <cframework/os>
#include <cframework/runtime>
#include <cframework/strings>  // the strings package: building and formatting text

error Main() {
	int32 port = 5959;
	uint64 sent = 1048576;
	float64 lost = 0.125;
	bool secure = true;

	os.WriteStdout(strings.Format("listening on port {}\n", FormatInt(port)));
	os.WriteStdout(strings.Format("{} bytes sent, {}% lost\n", FormatUint(sent), FormatFloat(lost * 100, 1)));	 // 1 decimal
	os.WriteStdout(strings.Format("secure: {}, flags {}\n", FormatBool(secure), FormatHex(0xbeef, 8)));		 // 8 hex digits
	os.WriteStdout(strings.Format("{{ and }} print a brace\n"));
	return nil;
}
