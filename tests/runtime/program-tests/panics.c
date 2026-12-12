// expect exit (unix): 134
// expect exit (windows): 3
// expect stderr: panic: the state cannot be reached
// expect stderr: panics.c:8 in Main
#include <cframework/runtime>

error Main() {
	Panic("the state cannot be reached");
}
