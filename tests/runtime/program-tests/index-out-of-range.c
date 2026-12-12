// expect exit (checks on, unix): 134
// expect exit (checks on, windows): 3
// expect exit (checks off): 0
// expect stderr (checks on): panic: index 5 out of range, length 1
// expect stderr (checks on): index-out-of-range.c:14 in Main
#include <cframework/os>
#include <cframework/runtime>

error Main() {
	stringArrayMC arguments = os.Args();
	byte storage[8] = {};
	byteArray one = part(NewArrayOf(byte, storage), 0, 1);
	if (arguments.Length == 1) {
		at(one, 5) = 1;  // within the storage, so harmless when the check is compiled out
	}
	return nil;
}
