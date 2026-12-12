#ifndef cframework_path_filepath_h
#define cframework_path_filepath_h

//
// cframework/path/filepath: paths as text, as Go's path/filepath.
// design.md section 12 ("Filesystem").
//
//		string name = filepath.Base(path);										// "src/main.c" → "main.c"
//		string joined = filepath.Join(allocator, NewStringOf("src"), name);	// "src/main.c", from the allocator
//
// Paths are strings with `/` on every OS. Nothing asks the OS anything; nothing here allocates but Join. As Go's,
// without cleaning: a path with "." or ".." parts keeps them.
//

#include <cframework/memory>
#include <cframework/types>

string cframework_filepath_Base(string path);	// "src/main.c" → "main.c"; trailing slashes are ignored; "" → "."
string cframework_filepath_Dir(string path);	// "src/main.c" → "src"; "main.c" → "."; "/main.c" → "/"
string cframework_filepath_Ext(string path);	// "src/main.c" → ".c"; "Makefile" → ""
bool cframework_filepath_IsAbs(string path);	// "/etc" on unix; "C:/Windows" on Windows

// `a` and `b` with one `/` between them, a new string from the allocator; free with strings.Delete. An empty part
// adds nothing, and a `/` that ends `a` is not doubled. Empty when out of memory.
string cframework_filepath_Join(AllocatorRef allocator, string a, string b);

// ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~
// The package: cframework_filepath_<Name> above is called as filepath.<Name>. The table is constant, so an
// optimised build calls the functions directly.

typedef struct {
	typeof(cframework_filepath_Base)* Base;
	typeof(cframework_filepath_Dir)* Dir;
	typeof(cframework_filepath_Ext)* Ext;
	typeof(cframework_filepath_IsAbs)* IsAbs;
	typeof(cframework_filepath_Join)* Join;
} cframeworkFilepathPackage;

[[maybe_unused]] static cframeworkFilepathPackage const filepath = {
	.Base = cframework_filepath_Base,
	.Dir = cframework_filepath_Dir,
	.Ext = cframework_filepath_Ext,
	.IsAbs = cframework_filepath_IsAbs,
	.Join = cframework_filepath_Join,
};

#endif
