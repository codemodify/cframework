#define WIN32_LEAN_AND_MEAN
#define UNICODE

#include <cframework/os>

#if defined(cframework_os_windows)

#include <windows.h>

#include <string.h>

static bool holdsZero(string text) { return text.Length > 0 && memchr(text.Data, 0, text.Length) != nil; }

// ~~~~ the environment: a UTF-8 copy of the process's own, made once and kept, so values can be views

static INIT_ONCE environmentOnce = INIT_ONCE_STATIC_INIT;
static char* environmentText;
static usize environmentLength;

static BOOL CALLBACK copyEnvironment(PINIT_ONCE once, PVOID parameter, PVOID* context) {
	(void)once;
	(void)parameter;
	(void)context;
	wchar_t* block = GetEnvironmentStringsW();
	if (block == nil) {
		return TRUE;
	}
	usize units = 0;
	while (block[units] != 0 || block[units + 1] != 0) {
		units++;
	}
	units += 2;
	int bytes = WideCharToMultiByte(CP_UTF8, 0, block, (int)units, nil, 0, nil, nil);
	if (bytes > 0) {
		environmentText = cframeworkAllocate(memory.System(), 1, (usize)bytes, 1, nil);	// kept for the process's life
		if (environmentText != nil) {
			WideCharToMultiByte(CP_UTF8, 0, block, (int)units, environmentText, bytes, nil, nil);
			environmentLength = (usize)bytes;
		}
	}
	FreeEnvironmentStringsW(block);
	return TRUE;
}

// names are compared without regard to case, as Windows does
static bool sameName(char const* entry, string name) {
	for (usize i = 0; i < name.Length; i++) {
		char a = entry[i];
		char b = name.Data[i];
		if (a == 0) {
			return false;
		}
		if (a >= 'a' && a <= 'z') {
			a = (char)(a - 32);
		}
		if (b >= 'a' && b <= 'z') {
			b = (char)(b - 32);
		}
		if (a != b) {
			return false;
		}
	}
	return entry[name.Length] == '=';
}

bool cframework_os_LookupEnv(string name, stringRef value) {
	Ensure(value != nil);
	*value = (string){nil, 0};
	if (name.Length == 0 || holdsZero(name) || memchr(name.Data, '=', name.Length) != nil) {
		return false;
	}
	InitOnceExecuteOnce(&environmentOnce, copyEnvironment, nil, nil);
	for (usize at = 0; at < environmentLength && environmentText[at] != 0;) {
		char const* entry = environmentText + at;
		usize length = strlen(entry);
		if (entry[0] != '=' && sameName(entry, name)) {	 // entries starting with `=` are cmd.exe's own
			*value = (string){entry + name.Length + 1, length - name.Length - 1};
			return true;
		}
		at += length + 1;
	}
	return false;
}

#endif
