// the wide-character command line and the console's code page; asked for before any system header
#define WIN32_LEAN_AND_MEAN
#define UNICODE

#include <cframework/memory>
#include <cframework/runtime>

#if defined(cframework_os_windows)

#include <stdio.h>
#include <stdlib.h>	 // _set_abort_behavior
#include <windows.h>
#include <shellapi.h>  // CommandLineToArgvW

// main's own arguments are in the system's "ANSI" code page, which cannot hold every name a user may type; the
// command line is read again as UTF-16 and turned into UTF-8, cframework's text everywhere. The console is told to
// show UTF-8 too. The arguments are copied once, into one allocation, and freed after Main.

// what Main asks for: set once, before Main runs, so every thread reads them without a lock; nil and empty again
// once it has returned
static AllocatorRef programAllocator;
static stringArrayMC programArguments;

AllocatorRef cframework_runtime_Allocator(void) { return programAllocator; }

stringArrayMC cframeworkProgramArguments(void) { return programArguments; }

int main(void) {
	AllocatorRef allocator = memory.System();
#if defined(cframework_mode_debug)
	MemoryCheckRef check = memory.NewCheck(allocator);
	if (check != nil) {
		allocator = memory.CheckAllocator(check);
	}
#endif
	SetConsoleOutputCP(CP_UTF8);
	// a panic ends the process as on unix, at once: no dialog, no error report waiting for someone to click
	_set_abort_behavior(0, _WRITE_ABORT_MSG | _CALL_REPORTFAULT);

	int count = 0;
	LPWSTR* wide = CommandLineToArgvW(GetCommandLineW(), &count);
	if (wide == nil || count < 0) {
		fputs("error: out of memory\n", stderr);
		return 1;
	}
	usize bytes = 0;
	for (int i = 0; i < count; i++) {
		int length = WideCharToMultiByte(CP_UTF8, 0, wide[i], -1, nil, 0, nil, nil);
		bytes += length > 0 ? (usize)length : 1;
	}
	stringArray arguments = stringArrayNew(allocator, (usize)count);
	charArray text = charArrayNew(allocator, bytes);
	if (arguments.Length != (usize)count || (bytes > 0 && text.Length != bytes)) {
		fputs("error: out of memory\n", stderr);
		return 1;
	}
	usize at = 0;
	for (int i = 0; i < count; i++) {
		int length = WideCharToMultiByte(CP_UTF8, 0, wide[i], -1, text.Data + at, (int)(bytes - at), nil, nil);
		usize kept = length > 0 ? (usize)length - 1 : 0;  // without the terminator
		at(arguments, i) = (string){text.Data + at, kept};
		at += kept + 1;
	}
	LocalFree(wide);

	programAllocator = allocator;
	programArguments = stringArrayView(arguments);
	error err = Main();
	programAllocator = nil;
	programArguments = (stringArrayMC){};

	stringArrayDelete(allocator, &arguments);
	charArrayDelete(allocator, &text);
#if defined(cframework_mode_debug)
	if (check != nil) {
		memory.CheckReport(check);
		memory.DeleteCheck(&check);
	}
#endif

	if (err == errors.Usage) {
		return 2;
	}
	if (err != nil) {
		fflush(stdout);
		fprintf(stderr, "error: %.*s\n", (int)err->Text.Length, err->Text.Data);
		return 1;
	}
	return 0;
}

#endif
