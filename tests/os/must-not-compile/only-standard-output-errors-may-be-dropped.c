// os.WriteStdout's error may be dropped, as Go's fmt.Println's is; any other write's may not
#include <cframework/os>
void Example(FileRef log, string text);
void Example(FileRef log, string text) {
#ifndef cframework_negative_control
	os.WriteString(log, text);
#else
	os.WriteStdout(text);
	os.WriteStderr(text);
	(void)log;
#endif
}
