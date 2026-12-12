#include <cframework/testing>

#include <cframework/memory>
#include <cframework/path/filepath>
#include <cframework/strings>

#include <string.h>

static bool Is(string actual, char const* expected) { return strings.Equal(actual, (string){expected, strlen(expected)}); }

Test(cframework/path/filepath, PathsArePulledApartLikeGos) {	 // expected values from Go's path/filepath
	Check(Is(filepath.Base(NewStringOf("src/main.c")), "main.c"));
	Check(Is(filepath.Base(NewStringOf("main.c")), "main.c"));
	Check(Is(filepath.Base(NewStringOf("src/")), "src"));
	Check(Is(filepath.Base(NewStringOf("/")), "/"));
	Check(Is(filepath.Base(NewStringOf("///")), "/"));
	Check(Is(filepath.Base(NewStringOf("")), "."));

	Check(Is(filepath.Dir(NewStringOf("src/main.c")), "src"));
	Check(Is(filepath.Dir(NewStringOf("a/b/c.h")), "a/b"));
	Check(Is(filepath.Dir(NewStringOf("main.c")), "."));
	Check(Is(filepath.Dir(NewStringOf("/main.c")), "/"));
	Check(Is(filepath.Dir(NewStringOf("a//b")), "a"));
	Check(Is(filepath.Dir(NewStringOf("src/")), "src"));
	Check(Is(filepath.Dir(NewStringOf("")), "."));

	Check(Is(filepath.Ext(NewStringOf("src/main.c")), ".c"));
	Check(Is(filepath.Ext(NewStringOf("archive.tar.gz")), ".gz"));
	Check(Is(filepath.Ext(NewStringOf("Makefile")), ""));
	Check(Is(filepath.Ext(NewStringOf("folder.d/Makefile")), ""));
	Check(Is(filepath.Ext(NewStringOf(".bashrc")), ".bashrc"));

#if defined(cframework_os_windows)
	Check(filepath.IsAbs(NewStringOf("C:/Windows")));
	Check(filepath.IsAbs(NewStringOf("//server/share")));
	Check(!filepath.IsAbs(NewStringOf("/etc")));  // on whatever drive is current
#else
	Check(filepath.IsAbs(NewStringOf("/etc")));
#endif
	Check(!filepath.IsAbs(NewStringOf("etc")));
	Check(!filepath.IsAbs(NewStringOf("")));
}

Test(cframework/path/filepath, JoinPutsOneSlashBetween) {
	MemoryCheckRef check = memory.NewCheck(memory.System());
	AllocatorRef allocator = memory.CheckAllocator(check);
	char const* cases[][3] = {
		{"src", "main.c", "src/main.c"}, {"src/", "main.c", "src/main.c"}, {"/", "etc", "/etc"},
		{"", "main.c", "main.c"},		 {"src", "", "src"},			   {"a/b", "c/d.h", "a/b/c/d.h"},
	};
	for (usize i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
		string joined = filepath.Join(allocator, (string){cases[i][0], strlen(cases[i][0])}, (string){cases[i][1], strlen(cases[i][1])});
		Check(Is(joined, cases[i][2]));
		strings.Delete(allocator, &joined);
	}
	string nothing = filepath.Join(allocator, NewStringOf(""), NewStringOf(""));
	Check(nothing.Length == 0);
	memory.CheckFailAllocation(check, 1);
	string none = filepath.Join(allocator, NewStringOf("src"), NewStringOf("main.c"));
	Check(none.Length == 0);  // out of memory
	Check(memory.CheckReport(check) == 0);
	memory.DeleteCheck(&check);
}
