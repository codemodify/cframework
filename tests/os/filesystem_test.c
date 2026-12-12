// link, symlink and stat, on unix, to set up and look at what the tests touch
#define _GNU_SOURCE

#include <cframework/path/filepath>
#include <cframework/testing>

#include <cframework/chrono>
#include <cframework/memory>
#include <cframework/os>
#include <cframework/strings>

#include <stdio.h>
#include <stdlib.h>
#if defined(cframework_os_unix)
#include <sys/stat.h>
#include <unistd.h>
#endif

// ~~~~ every test works inside the test run's own temporary folder

typedef struct {
	char text[1024];
} TestPath;

// "<the test folder>/<name>"
static string Place(TestPath* path, char const* name) {
	string folder = testing.TempDir();
	snprintf(path->text, sizeof(path->text), "%.*s/%s", (int)folder.Length, folder.Data, name);
	return (string){path->text, strlen(path->text)};
}

static bool Holds(string path, string expected) {
	byteArray contents;
	if (os.ReadFile(memory.System(), path, &contents) != nil) {
		return false;
	}
	bool same = strings.Equal(StringOfBytes(contents), expected);
	byteArrayDelete(memory.System(), &contents);
	return same;
}

#if defined(cframework_os_unix)
static uint32 PermissionsOf(string path) {
	struct stat about;
	return stat(path.Data, &about) == 0 ? (uint32)(about.st_mode & 0o777) : 0xFFFF;
}

static uint32 Masked(uint32 permissions) {
	mode_t mask = umask(0);
	umask(mask);
	return permissions & ~(uint32)mask;
}
#endif

static FileOptions const defaults = {};

// ~~~~ whole files

Test(cframework/os, WholeFilesGoOutAndComeBack) {
	TestPath path;
	string name = Place(&path, "whole.txt");
	Check(os.WriteFileString(name, NewStringOf("hello"), defaults) == nil);
	Check(Holds(name, NewStringOf("hello")));
	Check(os.WriteFileString(name, NewStringOf("a longer second text"), defaults) == nil);  // replaces it
	Check(Holds(name, NewStringOf("a longer second text")));
	Check(os.WriteFileString(name, NewStringOf("short"), defaults) == nil);
	Check(Holds(name, NewStringOf("short")));

	byte binary[] = {0, 1, 2, 0xFF, 0};
	Check(os.WriteFile(name, byteArrayView(NewArrayOf(byte, binary)), defaults) == nil);
	byteArray contents;
	Check(os.ReadFile(memory.System(), name, &contents) == nil);
	Check(contents.Length == 5 && memcmp(contents.Data, binary, 5) == 0);
	byteArrayDelete(memory.System(), &contents);
}

Test(cframework/os, AnEmptyFileReadsAsAnEmptyArray) {
	TestPath path;
	string name = Place(&path, "empty");
	Check(os.WriteFileString(name, NewStringOf(""), defaults) == nil);
	byteArray contents = {(byte*)1, 1};
	Check(os.ReadFile(memory.System(), name, &contents) == nil);
	Check(contents.Data == nil && contents.Length == 0);
}

Test(cframework/os, LargeFilesComeBackWhole) {
	TestPath path;
	string name = Place(&path, "large");
	byteArray written = byteArrayNew(memory.System(), 3 * 1024 * 1024 + 17);
	for (usize i = 0; i < written.Length; i++) {
		written.Data[i] = (byte)(i * 7 + i / 4096);
	}
	Check(os.WriteFile(name, byteArrayView(written), defaults) == nil);
	byteArray read;
	Check(os.ReadFile(memory.System(), name, &read) == nil);
	Check(read.Length == written.Length && memcmp(read.Data, written.Data, read.Length) == 0);
	byteArrayDelete(memory.System(), &read);
	byteArrayDelete(memory.System(), &written);
}

Test(cframework/os, ReplacingLeavesNoTemporaryFilesBehind) {
	TestPath path;
	string folder = Place(&path, "replacing");
	Check(os.MkdirAll(folder, defaults) == nil);
	TestPath file;
	string name = Place(&file, "replacing/settings");
	for (int32 i = 0; i < 20; i++) {
		Check(os.WriteFileString(name, NewStringOf("value"), defaults) == nil);
	}
	DirListing listing;
	Check(os.ReadDir(memory.System(), folder, &listing) == nil);
	Check(listing.Entries.Length == 1);
	Check(strings.Equal(at(listing.Entries, 0).Name, NewStringOf("settings")));
	os.DeleteDirListing(&listing);
}

Test(cframework/os, ReadingWhatIsNotAFileFails) {
	TestPath path;
	byteArray contents;
	Check(os.ReadFile(memory.System(), Place(&path, "missing"), &contents) == errors.NotFound);
	Check(contents.Data == nil && contents.Length == 0);
	Check(os.ReadFile(memory.System(), Place(&path, ""), &contents) == os.ErrIsADir);  // the temporary folder itself
	Check(os.ReadFile(memory.System(), NewStringOf(""), &contents) == errors.NotFound);
	Check(os.ReadFile(memory.System(), NewStringOf("whole.txt\0.jpg"), &contents) == errors.NotFound);  // no zero bytes
	static char longName[5000];
	memset(longName, 'a', sizeof(longName));
	Check(os.ReadFile(memory.System(), charArrayView(NewArrayOf(char, longName)), &contents) == os.ErrNameTooLong);
	Check(os.WriteFileString(Place(&path, "no/such/folder/file"), NewStringOf("x"), defaults) == errors.NotFound);
	Check(os.WriteFileString(Place(&path, ""), NewStringOf("x"), defaults) != nil);	 // over a folder
}

Test(cframework/os, FilesWhoseSizeIsUnknownAreReadToTheEnd) {
#if defined(cframework_os_linux)
	byteArray contents;
	Check(os.ReadFile(memory.System(), NewStringOf("/proc/self/status"), &contents) == nil);  // its size says 0
	Check(contents.Length > 100);
	Check(contents.Length > 5 && memcmp(contents.Data, "Name:", 5) == 0);
	byteArrayDelete(memory.System(), &contents);
#endif
}

Test(cframework/os, ReadFileReportsOutOfMemory) {
	TestPath path;
	string name = Place(&path, "memory");
	Check(os.WriteFileString(name, NewStringOf("some contents"), defaults) == nil);
	MemoryCheckRef check = memory.NewCheck(memory.System());
	byteArray contents;
	memory.CheckFailAllocation(check, 1);
	Check(os.ReadFile(memory.CheckAllocator(check), name, &contents) == errors.OutOfMemory);
	Check(os.ReadFile(memory.CheckAllocator(check), name, &contents) == nil);
	byteArrayDelete(memory.CheckAllocator(check), &contents);
#if defined(cframework_os_linux)
	for (usize failing = 1; failing <= 3; failing++) {	// the exact array, the list, the array copied from it
		memory.CheckFailAllocation(check, failing);
		error err = os.ReadFile(memory.CheckAllocator(check), NewStringOf("/proc/self/status"), &contents);
		Check(err == errors.OutOfMemory || err == nil);
		byteArrayDelete(memory.CheckAllocator(check), &contents);
	}
#endif
	Check(memory.CheckReport(check) == 0);
	memory.DeleteCheck(&check);
}

// ~~~~ open files

Test(cframework/os, OpenFilesWriteAppendAndRead) {
	TestPath path;
	string name = Place(&path, "log");
	FileRef file;
	Check(os.Open(memory.System(), &file, name, os.ForWriting, defaults) == nil);
	Check(os.WriteString(file, NewStringOf("first ")) == nil);
	byte bytes[] = {'l', 'i', 'n', 'e', '\n'};
	Check(os.Write(file, byteArrayView(NewArrayOf(byte, bytes))) == nil);
	Check(os.Sync(file) == nil);
	os.Close(&file);
	Check(file == nil);
	os.Close(&file);	// deleting nil does nothing

	Check(os.Open(memory.System(), &file, name, os.ForAppending, defaults) == nil);
	Check(os.WriteString(file, NewStringOf("second line\n")) == nil);
	os.Close(&file);
	Check(Holds(name, NewStringOf("first line\nsecond line\n")));

	Check(os.Open(memory.System(), &file, name, os.ForReading, defaults) == nil);
	byte piece[5];
	char gathered[64];
	usize total = 0;
	usize count;
	int32 reads = 0;
	do {
		Check(os.Read(file, NewArrayOf(byte, piece), &count) == nil);
		memcpy(gathered + total, piece, count);
		total += count;
		reads++;
	} while (count > 0 && total < sizeof(gathered) - sizeof(piece));
	os.Close(&file);
	Check(reads == 6);	// 23 bytes in pieces of 5, then the end
	Check(strings.Equal((string){gathered, total}, NewStringOf("first line\nsecond line\n")));

	Check(os.Open(memory.System(), &file, name, os.ForWriting, defaults) == nil);  // empties it
	os.Close(&file);
	Check(Holds(name, NewStringOf("")));
}

Test(cframework/os, NewFileReportsWhatWentWrong) {
	TestPath path;
	string name = Place(&path, "exclusive");
	FileRef file;
	Check(os.Open(memory.System(), &file, name, os.ForWritingNew, defaults) == nil);
	os.Close(&file);
	FileRef again = (FileRef)1;
	Check(os.Open(memory.System(), &again, name, os.ForWritingNew, defaults) == errors.AlreadyExists);
	Check(again == nil);
	Check(os.Open(memory.System(), &again, Place(&path, "missing"), os.ForReading, defaults) == errors.NotFound);
	Check(os.Open(memory.System(), &again, Place(&path, ""), os.ForReading, defaults) == os.ErrIsADir);
	Check(os.Open(memory.System(), &again, Place(&path, ""), os.ForWriting, defaults) == os.ErrIsADir);

	MemoryCheckRef check = memory.NewCheck(memory.System());
	memory.CheckFailAllocation(check, 1);
	Check(os.Open(memory.CheckAllocator(check), &again, Place(&path, "never-created"), os.ForWriting, defaults) == errors.OutOfMemory);
	Check(memory.CheckReport(check) == 0);
	memory.DeleteCheck(&check);
	FileInfo info;
	Check(os.Stat(Place(&path, "never-created"), &info) == errors.NotFound);	 // nothing was created
}

#if defined(cframework_os_linux)
static usize OpenDescriptors(void) {
	DirListing listing;
	if (os.ReadDir(memory.System(), NewStringOf("/proc/self/fd"), &listing) != nil) {
		return 0;
	}
	usize count = listing.Entries.Length;
	os.DeleteDirListing(&listing);
	return count;
}
#endif

Test(cframework/os, AnArenaClosesItsFiles) {
	TestPath path;
	string name = Place(&path, "arena");
	MemoryCheckRef check = memory.NewCheck(memory.System());
#if defined(cframework_os_linux)
	usize before = OpenDescriptors();
#endif
	ArenaRef arena = memory.NewArena(memory.CheckAllocator(check));
	FileRef first;
	FileRef second;
	Check(os.Open(memory.ArenaAllocator(arena), &first, name, os.ForWriting, defaults) == nil);
	Check(os.Open(memory.ArenaAllocator(arena), &second, name, os.ForReading, defaults) == nil);
	os.Close(&second);  // removes its cleanup: the arena closes only the first
	memory.DeleteArena(&arena);
#if defined(cframework_os_linux)
	Check(OpenDescriptors() == before);
#endif
	Check(memory.CheckReport(check) == 0);
	memory.DeleteCheck(&check);
}

Test(cframework/os, NewFilesGetTheirPermissions) {
#if defined(cframework_os_unix)	// Windows has no permission bits
	TestPath path;
	string name = Place(&path, "private");
	Check(os.WriteFileString(name, NewStringOf("secret"), (FileOptions){.Permissions = os.PermissionsPrivate}) == nil);
	Check(PermissionsOf(name) == 0o600);
	name = Place(&path, "tool");
	Check(os.WriteFileString(name, NewStringOf("#!/bin/sh\n"), (FileOptions){.Permissions = os.PermissionsExecutable}) == nil);
	Check(PermissionsOf(name) == Masked(0o755));
	name = Place(&path, "plain");
	FileRef file;
	Check(os.Open(memory.System(), &file, name, os.ForWriting, defaults) == nil);
	os.Close(&file);
	Check(PermissionsOf(name) == Masked(0o644));
	name = Place(&path, "keys");
	Check(os.MkdirAll(name, (FileOptions){.Permissions = os.PermissionsPrivate}) == nil);
	Check(PermissionsOf(name) == 0o700);
	name = Place(&path, "shared");
	Check(os.MkdirAll(name, defaults) == nil);
	Check(PermissionsOf(name) == Masked(0o755));
#endif
}

// ~~~~ information

Test(cframework/os, FileInfoSaysWhatAndWhichFile) {
	TestPath path;
	string name = Place(&path, "info");
	Check(os.WriteFileString(name, NewStringOf("12345"), defaults) == nil);
	FileInfo info;
	Check(os.Stat(name, &info) == nil);
	Check(info.Kind == os.KindFile);
	Check(info.Size == 5);
	Duration age = chrono.WallNow().nanoseconds - info.Modified.nanoseconds;
	Check(age > -5 * chrono.Second && age < 5 * chrono.Minute);

	FileInfo same;
#if defined(cframework_os_unix)
	TestPath other;
	string linked = Place(&other, "info-hard-link");
	Check(link(name.Data, linked.Data) == 0);
	Check(os.Stat(linked, &same) == nil);
	Check(os.SameFile(info.Identity, same.Identity));	 // one file, two names
#endif
	TestPath third;
	string renamed = Place(&third, "info-renamed");
	Check(os.Rename(name, renamed) == nil);
	Check(os.Stat(renamed, &same) == nil);
	Check(os.SameFile(info.Identity, same.Identity));	 // a rename keeps it
	string different = Place(&path, "info-other");
	Check(os.WriteFileString(different, NewStringOf("x"), defaults) == nil);
	Check(os.Stat(different, &same) == nil);
	Check(!os.SameFile(info.Identity, same.Identity));

#if defined(cframework_os_unix)	// Windows makes symbolic links only for administrators or in developer mode
	TestPath symbolic;
	string viaLink = Place(&symbolic, "info-symbolic-link");
	Check(symlink(renamed.Data, viaLink.Data) == 0);
	Check(os.Stat(viaLink, &same) == nil);
	Check(same.Kind == os.KindFile && same.Size == 5);	 // what the link points at
#endif

	Check(os.Stat(Place(&path, ""), &info) == nil);
	Check(info.Kind == os.KindDir);
	Check(os.Stat(Place(&path, "nowhere"), &info) == errors.NotFound);
	Check(os.Stat(Place(&path, "info-other/inside"), &info) == os.ErrNotADir);
}

// ~~~~ folders

Test(cframework/os, ReadDirListsSortedEntriesWithTheirKinds) {
	TestPath path;
	string folder = Place(&path, "listing");
	Check(os.MkdirAll(folder, defaults) == nil);
	char const* names[] = {"listing/b", "listing/a", "listing/c.txt", "listing/Z"};  // no two alike but for case: Windows'
																					 // file systems ignore case
	for (usize i = 0; i < 4; i++) {
		TestPath file;
		Check(os.WriteFileString(Place(&file, names[i]), NewStringOf("x"), defaults) == nil);
	}
	TestPath inner;
	Check(os.MkdirAll(Place(&inner, "listing/d"), defaults) == nil);
#if defined(cframework_os_unix)
	TestPath linkPath;
	Check(symlink("a", Place(&linkPath, "listing/e").Data) == 0);
	usize const expected = 6;
#else
	usize const expected = 5;  // no symbolic link: see above
#endif

	DirListing listing;
	Check(os.ReadDir(memory.System(), folder, &listing) == nil);
	Check(listing.Entries.Length == expected);
	if (listing.Entries.Length == expected) {
		char const* names[] = {"Z", "a", "b", "c.txt", "d", "e"};	// byte order: capitals first
		FileKind kinds[] = {os.KindFile, os.KindFile, os.KindFile, os.KindFile, os.KindDir, os.KindLink};
		for (usize i = 0; i < expected; i++) {
			DirEntry entry = at(listing.Entries, i);
			Check(strings.Equal(entry.Name, (string){names[i], strlen(names[i])}));
			Check(entry.Kind == kinds[i]);
		}
	}
	os.DeleteDirListing(&listing);
	Check(listing.Entries.Length == 0);

	Check(os.ReadDir(memory.System(), Place(&inner, "listing/d"), &listing) == nil);
	Check(listing.Entries.Length == 0);
	os.DeleteDirListing(&listing);
	Check(os.ReadDir(memory.System(), Place(&inner, "listing/none"), &listing) == errors.NotFound);
	Check(os.ReadDir(memory.System(), Place(&inner, "listing/a"), &listing) == os.ErrNotADir);
	os.DeleteDirListing(&listing);	// an empty listing deletes fine
}

Test(cframework/os, ReadDirHandlesManyEntriesAndRunningOut) {
	TestPath path;
	string folder = Place(&path, "many");
	Check(os.MkdirAll(folder, defaults) == nil);
	for (int32 i = 0; i < 300; i++) {
		TestPath file;
		char name[64];
		snprintf(name, sizeof(name), "many/file-%03d-with-a-longer-name", (int)i);
		Check(os.WriteFileString(Place(&file, name), NewStringOf(""), defaults) == nil);
	}
	MemoryCheckRef check = memory.NewCheck(memory.System());
	DirListing listing;
	Check(os.ReadDir(memory.CheckAllocator(check), folder, &listing) == nil);
	Check(listing.Entries.Length == 300);
	int32 wrong = 0;
	for (usize i = 1; i < listing.Entries.Length; i++) {
		string previous = at(listing.Entries, i - 1).Name;
		string current = at(listing.Entries, i).Name;
		wrong += memcmp(previous.Data, current.Data, previous.Length) >= 0;	 // same length here
	}
	Check(wrong == 0);
	os.DeleteDirListing(&listing);
	// each of its allocations failed in turn; a failure the lists recover from (their first room is retried on
	// the first append) gives a complete listing
	usize failures = 0;
	for (usize failing = 1; failing <= 64; failing++) {
		memory.CheckFailAllocation(check, failing);
		error err = os.ReadDir(memory.CheckAllocator(check), folder, &listing);
		if (err == nil) {
			Check(listing.Entries.Length == 300);
			os.DeleteDirListing(&listing);
			continue;
		}
		Check(err == errors.OutOfMemory);
		Check(listing.Entries.Length == 0);
		failures++;
	}
	Check(failures >= 10);	// both lists grew many times
	Check(memory.CheckReport(check) == 0);
	memory.DeleteCheck(&check);
}

Test(cframework/os, MkdirAllMakesWhatIsMissing) {
	TestPath path;
	string nested = Place(&path, "made/one/two/three");
	Check(os.MkdirAll(nested, defaults) == nil);
	FileInfo info;
	Check(os.Stat(nested, &info) == nil && info.Kind == os.KindDir);
	Check(os.MkdirAll(nested, defaults) == nil);	// there already
	TestPath trailing;
	Check(os.MkdirAll(Place(&trailing, "made/four/"), defaults) == nil);
	TestPath file;
	string blocking = Place(&file, "made/file");
	Check(os.WriteFileString(blocking, NewStringOf("x"), defaults) == nil);
	Check(os.MkdirAll(blocking, defaults) == os.ErrNotADir);
	TestPath under;
	Check(os.MkdirAll(Place(&under, "made/file/below"), defaults) == os.ErrNotADir);
}

Test(cframework/os, RemoveTakesFilesAndEmptyFolders) {
	TestPath folderPath;
	string folder = Place(&folderPath, "removing");
	Check(os.MkdirAll(folder, defaults) == nil);
	TestPath filePath;
	string file = Place(&filePath, "removing/file");
	Check(os.WriteFileString(file, NewStringOf("x"), defaults) == nil);

	Check(os.Remove(folder) == os.ErrDirNotEmpty);
	Check(os.Remove(file) == nil);
	Check(os.Remove(file) == errors.NotFound);
	Check(os.Remove(folder) == nil);  // empty now
	Check(os.Remove(folder) == errors.NotFound);
}

Test(cframework/os, RemoveAllTakesEverythingButFollowsNoLinks) {
	TestPath keptPath;
	Check(os.MkdirAll(Place(&keptPath, "kept"), defaults) == nil);
	TestPath outsidePath;
	string outside = Place(&outsidePath, "kept/precious");
	Check(os.WriteFileString(outside, NewStringOf("keep me"), defaults) == nil);

	char const* folders[] = {"tree", "tree/a", "tree/a/b", "tree/a/b/c", "tree/empty"};
	for (usize i = 0; i < 5; i++) {
		TestPath path;
		Check(os.MkdirAll(Place(&path, folders[i]), defaults) == nil);
	}
	for (int32 i = 0; i < 50; i++) {
		TestPath path;
		char name[64];
		snprintf(name, sizeof(name), "tree/a/b/c/file-%d", (int)i);
		Check(os.WriteFileString(Place(&path, name), NewStringOf("x"), defaults) == nil);
	}
#if defined(cframework_os_unix)
	TestPath linkPath;
	Check(symlink(keptPath.text, Place(&linkPath, "tree/a/to-kept").Data) == 0);
#endif

	TestPath tree;
	Check(os.RemoveAll(Place(&tree, "tree")) == nil);
	FileInfo info;
	Check(os.Stat(Place(&tree, "tree"), &info) == errors.NotFound);
	Check(Holds(outside, NewStringOf("keep me")));	// the link was removed, not followed
	Check(os.RemoveAll(Place(&tree, "tree")) == nil);	// not there: nothing to do
	TestPath single;
	Check(os.RemoveAll(Place(&single, "kept/precious")) == nil);	// a plain file
	Check(os.Stat(outside, &info) == errors.NotFound);
}

Test(cframework/os, RenameReplacesTheTarget) {
	TestPath fromPath;
	TestPath toPath;
	string from = Place(&fromPath, "rename-from");
	string to = Place(&toPath, "rename-to");
	Check(os.WriteFileString(from, NewStringOf("new"), defaults) == nil);
	Check(os.WriteFileString(to, NewStringOf("old"), defaults) == nil);
	Check(os.Rename(from, to) == nil);
	Check(Holds(to, NewStringOf("new")));
	Check(os.Rename(from, to) == errors.NotFound);
}

Test(cframework/os, GetwdIsAbsolute) {
	string current;
	Check(os.Getwd(memory.System(), &current) == nil);
	Check(filepath.IsAbs(current));
#if defined(cframework_os_unix)
	char expected[4096];
	Check(getcwd(expected, sizeof(expected)) != nil);
	Check(strings.Equal(current, (string){expected, strlen(expected)}));
#else
	Check(!strings.Contains(current, NewStringOf("\\")));  // `/` everywhere
#endif
	strings.Delete(memory.System(), &current);
}
