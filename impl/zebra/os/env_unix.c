#include <cframework/os>

#if defined(cframework_os_unix)

#include <string.h>

extern char** environ;	// this process's environment

static bool holdsZero(string text) { return text.Length > 0 && memchr(text.Data, 0, text.Length) != nil; }

bool cframework_os_LookupEnv(string name, stringRef value) {
	Ensure(value != nil);
	*value = (string){nil, 0};
	if (name.Length == 0 || holdsZero(name) || memchr(name.Data, '=', name.Length) != nil) {
		return false;
	}
	for (char** entry = environ; *entry != nil; entry++) {
		if (strncmp(*entry, name.Data, name.Length) == 0 && (*entry)[name.Length] == '=') {
			char const* text = *entry + name.Length + 1;
			*value = (string){text, strlen(text)};
			return true;
		}
	}
	return false;
}

#endif
