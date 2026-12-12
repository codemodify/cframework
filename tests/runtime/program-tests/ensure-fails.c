// expect exit (checks on, unix): 134
// expect exit (checks on, windows): 3
// expect exit (checks off): 0
// expect stderr (checks on): panic: arguments.Length == 99
// expect stderr (checks on): ensure-fails.c:11 in Main
#include <cframework/os>
#include <cframework/runtime>

error Main() {
	stringArrayMC arguments = os.Args();
	Ensure(arguments.Length == 99);
	return nil;
}
