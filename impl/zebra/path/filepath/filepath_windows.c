#include <cframework/path/filepath>

#if defined(cframework_os_windows)

// "C:/", "C:\", or a share: "//server/share"
bool cframework_filepath_IsAbs(string path) {
	if (path.Length >= 3 && path.Data[1] == ':' && (path.Data[2] == '/' || path.Data[2] == '\\')) {
		return true;
	}
	return path.Length >= 2 && (path.Data[0] == '/' || path.Data[0] == '\\') && (path.Data[1] == '/' || path.Data[1] == '\\');
}

#endif
