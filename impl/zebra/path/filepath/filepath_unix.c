#include <cframework/path/filepath>

#if defined(cframework_os_unix)

bool cframework_filepath_IsAbs(string path) { return path.Length > 0 && path.Data[0] == '/'; }

#endif
