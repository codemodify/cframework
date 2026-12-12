//
// filesystem: whole files written atomically and read back, open files, information, folders and paths.
//
//		brick build && output/linux-amd64-debug/filesystem
//

#include <cframework/os>
#include <cframework/path/filepath>
#include <cframework/runtime>
#include <cframework/strings>

error Main() {
	AllocatorRef allocator = runtime.Allocator();
	auto folder = NewStringOf("filesystem-sample");
	auto settings = NewStringOf("filesystem-sample/settings.conf");
	auto events = NewStringOf("filesystem-sample/events.log");
	error err = os.MkdirAll(folder, (FileOptions){});
	if (err != nil) {
		return err;
	}

	// a whole file, replaced atomically: other programs see the old contents or the new, never half
	err = os.WriteFileString(settings, NewStringOf("mtu 1400\n"), (FileOptions){.Permissions = os.PermissionsPrivate});
	byteArray contents = {};
	err = err != nil ? err : os.ReadFile(allocator, settings, &contents);
	if (err == nil) {
		os.WriteStdout(strings.Format("read back: {}\n", FormatString(strings.TrimSpace(StringOfBytes(contents)))));
	}
	byteArrayDelete(allocator, &contents);

	// an open file, appended to; closed at every return
	Deferred(os, Close) FileRef log = nil;
	err = err != nil ? err : os.Open(allocator, &log, events, os.ForAppending, (FileOptions){});
	err = err != nil ? err : os.WriteString(log, NewStringOf("started\n"));
	err = err != nil ? err : os.WriteString(log, NewStringOf("stopped\n"));

	// information, and a folder's entries, sorted by name
	FileInfo info = {};
	err = err != nil ? err : os.Stat(settings, &info);
	if (err == nil) {
		os.WriteStdout(strings.Format("{}: {} bytes, a file: {}\n", FormatString(filepath.Base(settings)), FormatUint(info.Size), FormatBool(info.Kind == os.KindFile)));
	}
	Deferred(os, DeleteDirListing) DirListing listing = {};
	err = err != nil ? err : os.ReadDir(allocator, folder, &listing);
	for (usize i = 0; err == nil && i < len(listing.Entries); i++) {
		os.WriteStdout(strings.Format("in the folder: {}\n", FormatString(at(listing.Entries, i).Name)));
	}

	// paths are strings with / on every OS
	os.WriteStdout(strings.Format("{} is in {}, its extension {}; absolute: {}\n", FormatString(filepath.Base(events)), FormatString(filepath.Dir(events)),
				  FormatString(filepath.Ext(events)), FormatBool(filepath.IsAbs(events))));

	os.Close(&log);
	error removed = os.RemoveAll(folder);
	return err != nil ? err : removed;
}
