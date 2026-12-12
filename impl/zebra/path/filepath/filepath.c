#include <cframework/path/filepath>

// What every platform shares: paths are plain text with `/` everywhere. Only what is absolute differs, in
// filepath_unix.c and filepath_windows.c.

// the length without trailing slashes, keeping one when the path is nothing but slashes
static usize pathTrimmed(string path) {
	usize length = path.Length;
	while (length > 1 && path.Data[length - 1] == '/') {
		length--;
	}
	return length;
}

// where the last part starts, in the first `length` bytes
static usize pathLastPart(string path, usize length) {
	usize start = length;
	while (start > 0 && path.Data[start - 1] != '/') {
		start--;
	}
	return start;
}

string cframework_filepath_Base(string path) {
	if (path.Length == 0) {
		return NewStringOf(".");
	}
	usize length = pathTrimmed(path);
	usize start = pathLastPart(path, length);
	if (start == length) {
		return NewStringOf("/");  // nothing but slashes
	}
	return part(path, start, length);
}

string cframework_filepath_Dir(string path) {
	usize start = pathLastPart(path, path.Length);
	if (start == 0) {
		return NewStringOf(".");
	}
	usize end = start;
	while (end > 1 && path.Data[end - 1] == '/') {
		end--;	// the slashes between the folder and the last part
	}
	return part(path, 0, end);
}

string cframework_filepath_Ext(string path) {
	for (usize i = path.Length; i > 0 && path.Data[i - 1] != '/'; i--) {
		if (path.Data[i - 1] == '.') {
			return part(path, i - 1, path.Length);
		}
	}
	return part(path, path.Length, path.Length);
}

string cframework_filepath_Join(AllocatorRef allocator, string a, string b) {
	usize slash = a.Length > 0 && b.Length > 0 && a.Data[a.Length - 1] != '/' ? 1 : 0;
	usize length = a.Length + slash + b.Length;
	if (length == 0) {
		return (string){};
	}
	char* data = cframeworkAllocate(allocator, length, sizeof(char), alignof(char), cframeworkPackageSite("filepath.Join"));
	if (data == nil) {
		return (string){};
	}
	if (a.Length > 0) {
		memcpy(data, a.Data, a.Length);
	}
	if (slash == 1) {
		data[a.Length] = '/';
	}
	if (b.Length > 0) {
		memcpy(data + a.Length + slash, b.Data, b.Length);
	}
	return (string){data, length};
}
