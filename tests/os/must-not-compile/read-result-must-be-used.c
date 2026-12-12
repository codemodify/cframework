// a read can fail: its error cannot be ignored
#include <cframework/os>
usize Example(AllocatorRef allocator, string path);
usize Example(AllocatorRef allocator, string path) {
	byteArray contents = {nil, 0};
#ifndef cframework_negative_control
	os.ReadFile(allocator, path, &contents);
#else
	if (os.ReadFile(allocator, path, &contents) != nil) {
		return 0;
	}
#endif
	usize length = contents.Length;
	byteArrayDelete(allocator, &contents);
	return length;
}
