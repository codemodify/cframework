#ifndef cframework_runtime_h
#define cframework_runtime_h

//
// cframework/runtime: where a program starts, how it ends, and how it panics.
// design.md section 4 ("Program entry"); under-the-hood.md section 3.
//
// cframework provides `main`. The application writes `error Main()`, and asks for what C's main is handed:
//
//		error Main() {
//			AllocatorRef allocator = runtime.Allocator();	 // the program's first allocator
//			stringArrayMC arguments = os.Args();			 // the command line, the program's name first (cframework/os)
//			...
//		}
//
// Returning nil exits with status 0, an error prints "error: <its text>" and exits with 1, and errors.Usage exits
// with 2 without printing more (whoever returned it has said what was wrong). In Debug the allocator is a memory
// check, and anything never freed is reported when Main returns.
//
// runtime.Allocator() is where allocators start, not a way around passing them: the program asks for it at its top
// and passes it down, and everything below takes an AllocatorRef. cframework's own blocks never call it.
//

#include <cframework/memory>
#include <cframework/types>

[[nodiscard]] error Main(void);

AllocatorRef cframework_runtime_Allocator(void);  // the same for every thread; set before Main runs, until it returns

// for os.Args: views of the command line, valid until Main returns
stringArrayMC cframeworkProgramArguments(void);

// ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~
// The package: cframework_runtime_<Name> above is called as runtime.<Name>. The table is constant, so an optimised
// build calls the functions directly.

typedef struct {
	typeof(cframework_runtime_Allocator)* Allocator;
} cframeworkRuntimePackage;

[[maybe_unused]] static cframeworkRuntimePackage const runtime = {
	.Allocator = cframework_runtime_Allocator,
};

#endif
