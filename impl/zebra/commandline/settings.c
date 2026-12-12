#include <cframework/commandline>
#include <cframework/os>

// apart from commandline.c, so that only a program with a settings-file option reaches the filesystem's code
error cframeworkReadSettings(AllocatorRef allocator, string path, byteArrayRef contents) { return os.ReadFile(allocator, path, contents); }
