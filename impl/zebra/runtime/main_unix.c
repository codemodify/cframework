#include <cframework/memory>
#include <cframework/runtime>

#if defined(cframework_os_unix)

#include <stdio.h>

// The command line becomes strings that are views of argv's own bytes: nothing is copied. Only the array of
// strings is allocated, from the program's allocator.

// what Main asks for: set once, before Main runs, so every thread reads them without a lock; nil and empty again
// once it has returned
static AllocatorRef programAllocator;
static stringArrayMC programArguments;

AllocatorRef cframework_runtime_Allocator(void) { return programAllocator; }

stringArrayMC cframeworkProgramArguments(void) { return programArguments; }

int main(int argc, char** argv) {
	AllocatorRef allocator = memory.System();
#if defined(cframework_mode_debug)
	MemoryCheckRef check = memory.NewCheck(allocator);
	if (check != nil) {
		allocator = memory.CheckAllocator(check);
	}
#endif

	stringArray arguments = stringArrayNew(allocator, (usize)argc);
	if (arguments.Length != (usize)argc) {
		fputs("error: out of memory\n", stderr);
		return 1;
	}
	for (usize i = 0; i < arguments.Length; i++) {
		at(arguments, i) = (string){argv[i], strlen(argv[i])};
	}

	programAllocator = allocator;
	programArguments = stringArrayView(arguments);
	error err = Main();
	programAllocator = nil;
	programArguments = (stringArrayMC){};

	stringArrayDelete(allocator, &arguments);
#if defined(cframework_mode_debug)
	if (check != nil) {
		memory.CheckReport(check);
		memory.DeleteCheck(&check);
	}
#endif

	if (err == errors.Usage) {
		return 2;  // the command line block has already said what was wrong
	}
	if (err != nil) {
		fflush(stdout);
		fprintf(stderr, "error: %.*s\n", (int)err->Text.Length, err->Text.Data);
		return 1;
	}
	return 0;
}

#endif
