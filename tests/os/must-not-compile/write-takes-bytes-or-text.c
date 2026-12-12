// files hold bytes: numbers wider than a byte must be encoded first, in an order the reader knows
#include <cframework/os>
error Example(string path);
error Example(string path) {
	uint32 numbers[2] = {1, 2};
	byte bytes[2] = {1, 2};
#ifndef cframework_negative_control
	(void)bytes;
	return os.WriteFile(path, BytesOf(NewArrayOf(uint32, numbers)), (FileOptions){});
#else
	(void)numbers;
	return os.WriteFile(path, BytesOf(NewArrayOf(byte, bytes)), (FileOptions){});
#endif
}
