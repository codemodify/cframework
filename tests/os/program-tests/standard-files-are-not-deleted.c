// expect exit (unix): 134
// expect exit (windows): 3
// expect stderr: panic: deleting a standard file: it belongs to the process
#include <cframework/os>
#include <cframework/runtime>

error Main() {
	FileRef output = os.Stdout();
	os.Close(&output);
	return nil;
}
