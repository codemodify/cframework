//
// Step 1 of 10: hello, world.
//
// In C a program starts at main(). With cframework, cframework writes main() and calls yours: Main, which takes
// nothing. What C's main is handed, a program asks for when it needs it: the command line from os.Args()
// (step 3), and memory from runtime.Allocator() (step 5).
//
// Main returns an error rather than an int. nil means no error, and the program exits with status 0.
//
// os.WriteStdout is WriteStdout from the `os` package. A package is a table of functions, so a call reads
// package.Name, as in Go. NewStringOf("hello\n") turns a literal into a cframework string (step 3 says what that is);
// S("hello\n") is the same, shorter.
//
//		brick build && output/linux-amd64-debug/01-hello
//

#include <cframework/os>	   // the os package: standard output, files, the command line
#include <cframework/runtime>  // Main

error Main() {
	return os.WriteStdout(NewStringOf("hello, world\n"));	// nil, or why the write failed
}
