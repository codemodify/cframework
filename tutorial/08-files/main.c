//
// Step 8 of 10: files.
//
// fopen, fgets, fclose, and errno to say what went wrong. With cframework a whole file is one call each way, an open
// file is closed by Deferred at every return (step 6), and a missing file is errors.NotFound, compared with ==.
// Paths are strings, with / on every OS, Windows included.
//
//		brick build && output/linux-amd64-debug/08-files
//

#include <cframework/os>
#include <cframework/runtime>
#include <cframework/strings>

error Main() {
	AllocatorRef allocator = runtime.Allocator();
	string path = NewStringOf("notes.txt");

	// a whole file in one call; it is written aside, then renamed, so a reader sees the old contents or the new
	error err = os.WriteFileString(path, NewStringOf("first line\n"), (FileOptions){});
	if (err != nil) {
		return err;
	}

	// an open file, to add to it; closed at every return
	Deferred(os, Close) FileRef file = nil;
	err = os.Open(allocator, &file, path, os.ForAppending, (FileOptions){});
	if (err != nil) {
		return err;
	}
	err = os.WriteString(file, NewStringOf("second line\n"));
	if (err != nil) {
		return err;
	}
	os.Close(&file);	 // now, before reading it back; Deferred then finds nil, and has nothing to do

	// a whole file read into memory from the allocator, as bytes, which are deleted after; StringOfBytes sees them as text
	byteArray contents = {};
	err = os.ReadFile(allocator, path, &contents);
	if (err != nil) {
		return err;
	}
	string text = strings.TrimSpace(StringOfBytes(contents));
	os.WriteStdout(strings.Format("{} holds {} bytes:\n{}\n", FormatString(path), FormatUint(len(contents)), FormatString(text)));
	byteArrayDelete(allocator, &contents);

	// a file that is not there
	err = os.ReadFile(allocator, NewStringOf("no-such-file.txt"), &contents);
	os.WriteStdout(strings.Format("no-such-file.txt: {}; errors.NotFound: {}\n", FormatError(err), FormatBool(err == errors.NotFound)));

	return os.Remove(path);
}
