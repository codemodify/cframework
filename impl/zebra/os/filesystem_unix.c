// POSIX 2008 calls (openat, fdopendir, fstatat), the kind of a folder entry, and 64-bit file sizes on 32-bit
// systems need more than strict C99 shows; asked for before any system header
#define _GNU_SOURCE
#define _FILE_OFFSET_BITS 64

#include <cframework/chrono>
#include <cframework/concurrency/atomic>
#include <cframework/memory>
#include <cframework/os>

#if defined(cframework_os_unix)

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>	 // snprintf, for the names of new files
#include <stdlib.h>	 // qsort
#include <sys/stat.h>
#include <unistd.h>

// Every descriptor is opened close-on-exec, so programs this one starts never inherit its files. Interrupted
// calls are repeated. Paths are copied into a zero-terminated buffer on the stack for the OS.

enum {
	nativePathSize = 4096,		   // with the terminating zero: Linux's PATH_MAX
	largestCall = 1 << 30,		   // bytes per read or write; the OS may take less than it is asked anyway
	probeSize = 4096,			   // what ReadFile reads past the size it was told
	temporaryAttempts = 100,	   // names tried for a new file before giving up
};

typedef struct {
	char text[nativePathSize];
} NativePath;

// the path as the OS wants it. An empty path, or one with a zero byte inside, names no file.
static error nativePath(string path, NativePath* native) {
	if (path.Length >= sizeof(native->text)) {
		return os.ErrNameTooLong;
	}
	if (path.Length == 0 || memchr(path.Data, 0, path.Length) != nil) {
		return errors.NotFound;
	}
	memcpy(native->text, path.Data, path.Length);
	native->text[path.Length] = 0;
	return nil;
}

static error fileError(int code) {
	switch (code) {
	case ENOENT:
		return errors.NotFound;
	case EEXIST:
		return errors.AlreadyExists;
	case EACCES:
	case EPERM:
	case EROFS:
		return errors.PermissionDenied;
	case ENOSPC:
#if defined(EDQUOT)
	case EDQUOT:
#endif
		return errors.NoSpace;
	case ENOTDIR:
		return os.ErrNotADir;
	case EISDIR:
		return os.ErrIsADir;
#if ENOTEMPTY != EEXIST	 // the same code on a few old systems
	case ENOTEMPTY:
		return os.ErrDirNotEmpty;
#endif
	case ENAMETOOLONG:
		return os.ErrNameTooLong;
	case ENOMEM:
		return errors.OutOfMemory;
	default:
		return errors.System;
	}
}

static mode_t filePermissions(FilePermissions permissions, bool folder) {
	Ensure(permissions >= os.PermissionsDefault && permissions <= os.PermissionsExecutable);
	switch (permissions) {
	case cframework_os_PermissionsPrivate:
		return folder ? 0o700 : 0o600;
	case cframework_os_PermissionsExecutable:
		return 0o755;
	case cframework_os_PermissionsDefault:
		break;
	}
	return folder ? 0o755 : 0o644;
}

static FileKind fileKindOf(mode_t mode) {
	if (S_ISREG(mode)) {
		return os.KindFile;
	}
	if (S_ISDIR(mode)) {
		return os.KindDir;
	}
	if (S_ISLNK(mode)) {
		return os.KindLink;
	}
	return os.KindOther;
}

static bool isFolder(char const* path) {
	struct stat about;
	return stat(path, &about) == 0 && S_ISDIR(about.st_mode);
}

static bool descriptorIsFolder(int descriptor) {
	struct stat about;
	return fstat(descriptor, &about) == 0 && S_ISDIR(about.st_mode);
}

static int openAt(int folder, char const* path, int flags, mode_t mode) {
	int descriptor;
	do {
		descriptor = openat(folder, path, flags | O_CLOEXEC, mode);
	} while (descriptor < 0 && errno == EINTR);
	return descriptor;
}

// not repeated when interrupted: Linux has closed the descriptor by then, and it may already be someone else's
static void closeDescriptor(int descriptor) { close(descriptor); }

// fills `length` bytes, or stops at the end of the file; `filled` says how far it got
static error readFully(int descriptor, byteRef data, usize length, usizeRef filled) {
	*filled = 0;
	while (*filled < length) {
		usize left = length - *filled;
		ssize_t got = read(descriptor, data + *filled, left < largestCall ? left : largestCall);
		if (got < 0) {
			if (errno == EINTR) {
				continue;
			}
			return fileError(errno);
		}
		if (got == 0) {
			break;
		}
		*filled += (usize)got;
	}
	return nil;
}

static error writeFully(int descriptor, byte const* data, usize length) {
	while (length > 0) {
		ssize_t written = write(descriptor, data, length < largestCall ? length : largestCall);
		if (written < 0) {
			if (errno == EINTR) {
				continue;
			}
			return fileError(errno);
		}
		if (written == 0) {
			return errors.System;  // the OS took nothing and gave no reason: going round again would never end
		}
		data += written;
		length -= (usize)written;
	}
	return nil;
}

// ~~~~ whole files

// The size the OS gives is a hint: a file can grow or shrink while it is read, and some (those under /proc) say
// 0. So the read goes into exactly that many bytes first, then one more read checks the end really is there; only
// when it is not does the rest go through a list, copied into an exact array at the end. The caller frees the
// array with byteArrayDelete, which needs its length to be the allocation's.
static error readToTheEnd(AllocatorRef allocator, int descriptor, usize expected, byteArrayRef contents) {
	byteArray exact = byteArrayNew(allocator, expected);
	if (exact.Length != expected) {
		return errors.OutOfMemory;
	}
	usize filled;
	error err = readFully(descriptor, exact.Data, expected, &filled);
	byte probe[probeSize];
	usize probed = 0;
	if (err == nil && filled == expected) {
		err = readFully(descriptor, probe, sizeof(probe), &probed);
	}
	if (err == nil && filled == expected && probed == 0) {
		*contents = exact;
		return nil;
	}

	byteList rest = byteListNew(allocator, (ListOptions){.Capacity = filled + probed + probeSize});
	if (err == nil) {
		err = cframeworkListAppendMany(&rest, sizeof(rest), exact.Data, filled, 1, false, nil, cframeworkAllocationHere);
	}
	byteArrayDelete(allocator, &exact);
	while (err == nil && probed > 0) {
		err = cframeworkListAppendMany(&rest, sizeof(rest), probe, probed, 1, false, nil, cframeworkAllocationHere);
		if (err == nil && probed == sizeof(probe)) {
			err = readFully(descriptor, probe, sizeof(probe), &probed);
		} else {
			probed = 0;
		}
	}
	if (err == nil) {
		exact = byteArrayNew(allocator, rest.Length);
		if (exact.Length == rest.Length) {
			byteArrayCopy(exact, byteListView(&rest));
			*contents = exact;
		} else {
			err = errors.OutOfMemory;
		}
	}
	byteListDelete(&rest);
	return err;
}

error cframework_os_ReadFile(AllocatorRef allocator, string path, byteArrayRef contents) {
	Ensure(allocator != nil);
	Ensure(contents != nil);
	*contents = (byteArray){nil, 0};
	NativePath native;
	error err = nativePath(path, &native);
	if (err != nil) {
		return err;
	}
	int descriptor = openAt(AT_FDCWD, native.text, O_RDONLY, 0);
	if (descriptor < 0) {
		return fileError(errno);
	}
	struct stat about;
	if (fstat(descriptor, &about) != 0) {
		err = fileError(errno);
	} else if (S_ISDIR(about.st_mode)) {
		err = os.ErrIsADir;
	} else if (S_ISREG(about.st_mode) && (uint64)about.st_size > usizeMax) {
		err = errors.OutOfMemory;  // larger than a 32-bit system can hold
	} else {
		err = readToTheEnd(allocator, descriptor, S_ISREG(about.st_mode) ? (usize)about.st_size : 0, contents);
	}
	closeDescriptor(descriptor);
	return err;
}

static AtomicUint32 temporaryCounter;

error cframework_os_WriteFile(string path, byteArrayMC contents, FileOptions options) {
	NativePath native;
	error err = nativePath(path, &native);
	if (err != nil) {
		return err;
	}
	mode_t permissions = filePermissions(options.Permissions, false);

	// next to the file, so the rename stays within one file system: "<path>.<process>-<counter>.tmp"
	NativePath temporary;
	int descriptor = -1;
	for (int32 attempt = 0; descriptor < 0; attempt++) {
		int length = snprintf(temporary.text, sizeof(temporary.text), "%s.%ld-%lu.tmp", native.text, (long)getpid(),
							  (unsigned long)atomic.AddUint32(&temporaryCounter, 1));
		if (length < 0 || (usize)length >= sizeof(temporary.text)) {
			return os.ErrNameTooLong;
		}
		descriptor = openAt(AT_FDCWD, temporary.text, O_WRONLY | O_CREAT | O_EXCL, permissions);
		if (descriptor < 0 && (errno != EEXIST || attempt == temporaryAttempts)) {
			return fileError(errno);
		}
	}

	err = writeFully(descriptor, contents.Data, contents.Length);
	if (close(descriptor) != 0 && err == nil && errno != EINTR) {
		err = fileError(errno);	 // network file systems may report a failed write only here
	}
	if (err == nil && rename(temporary.text, native.text) != 0) {
		err = fileError(errno);
	}
	if (err != nil) {
		unlink(temporary.text);
	}
	return err;
}

// ~~~~ open files

struct File {
	int descriptor;
	AllocatorRef allocator;
	pointer cleanup;
};

static void fileCleanup(pointer object) {
	FileRef file = object;
	closeDescriptor(file->descriptor);
}

// the three every process starts with; they belong to the process, not to an allocator
static File standardFiles[3] = {{0, nil, nil}, {1, nil, nil}, {2, nil, nil}};

FileRef cframework_os_Stdin(void) { return &standardFiles[0]; }
FileRef cframework_os_Stdout(void) { return &standardFiles[1]; }
FileRef cframework_os_Stderr(void) { return &standardFiles[2]; }

error cframework_os_Open(AllocatorRef allocator, FileRefRef file, string path, FileOpen how, FileOptions options) {
	Ensure(allocator != nil);
	Ensure(file != nil);
	Ensure(how >= os.ForReading && how <= os.ForWritingNew);
	*file = nil;
	NativePath native;
	error err = nativePath(path, &native);
	if (err != nil) {
		return err;
	}
	int flags = O_RDONLY;
	switch (how) {
	case cframework_os_ForReading:
		break;
	case cframework_os_ForWriting:
		flags = O_WRONLY | O_CREAT | O_TRUNC;
		break;
	case cframework_os_ForAppending:
		flags = O_WRONLY | O_CREAT | O_APPEND;
		break;
	case cframework_os_ForWritingNew:
		flags = O_WRONLY | O_CREAT | O_EXCL;
		break;
	}
	mode_t permissions = filePermissions(options.Permissions, false);

	// the record first: running out of memory must not leave a file created or emptied
	FileRef opened = cframeworkAllocate(allocator, 1, sizeof(File), alignof(File), cframeworkAllocationHere);
	if (opened == nil) {
		return errors.OutOfMemory;
	}
	opened->allocator = allocator;
	opened->descriptor = openAt(AT_FDCWD, native.text, flags, permissions);
	if (opened->descriptor < 0) {
		err = fileError(errno);
	} else if (how == os.ForReading && descriptorIsFolder(opened->descriptor)) {
		err = os.ErrIsADir;	 // unix opens a folder for reading; only the first read would fail
	} else if (memory.AddCleanup(allocator, fileCleanup, opened, &opened->cleanup) != nil) {
		err = errors.OutOfMemory;
	}
	if (err != nil) {
		if (opened->descriptor >= 0) {
			closeDescriptor(opened->descriptor);
		}
		cframeworkFree(allocator, opened, 1, sizeof(File), alignof(File), cframeworkAllocationHere);
		return err;
	}
	*file = opened;
	return nil;
}

void cframework_os_Close(FileRefRef file) {
	Ensure(file != nil);
	FileRef deleting = *file;
	if (deleting == nil) {
		return;
	}
	if (deleting >= &standardFiles[0] && deleting <= &standardFiles[2]) {
		Panic("deleting a standard file: it belongs to the process");
	}
	closeDescriptor(deleting->descriptor);
	memory.RemoveCleanup(deleting->allocator, deleting->cleanup);
	cframeworkFree(deleting->allocator, deleting, 1, sizeof(File), alignof(File), cframeworkAllocationHere);
	*file = nil;
}

error cframework_os_Read(FileRef file, byteArray into, usizeRef count) {
	Ensure(file != nil);
	Ensure(count != nil);
	*count = 0;
	if (into.Length == 0) {
		return nil;
	}
	ssize_t got;
	do {
		got = read(file->descriptor, into.Data, into.Length < largestCall ? into.Length : largestCall);
	} while (got < 0 && errno == EINTR);
	if (got < 0) {
		return fileError(errno);
	}
	*count = (usize)got;
	return nil;
}

error cframework_os_Write(FileRef file, byteArrayMC data) {
	Ensure(file != nil);
	return writeFully(file->descriptor, data.Data, data.Length);
}

error cframework_os_Sync(FileRef file) {
	Ensure(file != nil);
#if defined(cframework_os_darwin)
	if (fcntl(file->descriptor, F_FULLFSYNC) == 0) {
		return nil;	 // macOS's fsync leaves the data in the drive's own cache; this one does not
	}
#endif
	int status;
	do {
		status = fsync(file->descriptor);
	} while (status != 0 && errno == EINTR);
	return status == 0 ? nil : fileError(errno);
}

// ~~~~ information

static Time timeOf(struct timespec when) {
	Time time = {int64Max};
	if (when.tv_sec < int64Max / chrono.Second && when.tv_sec > int64Min / chrono.Second) {
		time.nanoseconds = (int64)when.tv_sec * chrono.Second + when.tv_nsec;
	} else if (when.tv_sec < 0) {
		time.nanoseconds = int64Min;
	}
	return time;
}

error cframework_os_Stat(string path, FileInfoRef info) {
	Ensure(info != nil);
	*info = (FileInfo){};
	NativePath native;
	error err = nativePath(path, &native);
	if (err != nil) {
		return err;
	}
	struct stat about;
	if (stat(native.text, &about) != 0) {
		return fileError(errno);
	}
	info->Kind = fileKindOf(about.st_mode);
	info->Size = about.st_size > 0 ? (uint64)about.st_size : 0;
#if defined(cframework_os_darwin)
	info->Modified = timeOf(about.st_mtimespec);
#else
	info->Modified = timeOf(about.st_mtim);
#endif
	info->Identity = (FileIdentity){(uint64)about.st_dev, (uint64)about.st_ino};
	return nil;
}

// ~~~~ folders

// the kind the folder entry says; file systems that do not say (and systems without the field) are asked
static FileKind entryKind(DIR* folder, struct dirent* entry) {
#if defined(DT_UNKNOWN)
	switch (entry->d_type) {
	case DT_REG:
		return os.KindFile;
	case DT_DIR:
		return os.KindDir;
	case DT_LNK:
		return os.KindLink;
	case DT_UNKNOWN:
		break;
	default:
		return os.KindOther;
	}
#endif
	struct stat about;
	if (fstatat(dirfd(folder), entry->d_name, &about, AT_SYMLINK_NOFOLLOW) != 0) {
		return os.KindOther;  // removed since the folder was read
	}
	return fileKindOf(about.st_mode);
}

static bool isDotOrDotDot(char const* name) { return name[0] == '.' && (name[1] == 0 || (name[1] == '.' && name[2] == 0)); }

static int entryOrder(void const* a, void const* b) {
	DirEntry const* left = a;
	DirEntry const* right = b;
	usize shorter = left->Name.Length < right->Name.Length ? left->Name.Length : right->Name.Length;
	int order = memcmp(left->Name.Data, right->Name.Data, shorter);
	if (order != 0) {
		return order;
	}
	return left->Name.Length < right->Name.Length ? -1 : left->Name.Length > right->Name.Length ? 1 : 0;
}

// the entries of an open folder; takes the descriptor over, and closes it when that fails
static DIR* openFolder(int descriptor) {
	DIR* folder = fdopendir(descriptor);
	if (folder == nil) {
		int code = errno;
		closeDescriptor(descriptor);
		errno = code;
	}
	return folder;
}

// The names go into one list of bytes, back to back, and the entries into another; the entries point into the
// names only once both are complete, since the names' list may move while it grows.
error cframework_os_ReadDir(AllocatorRef allocator, string path, DirListingRef listing) {
	Ensure(allocator != nil);
	Ensure(listing != nil);
	*listing = (DirListing){};
	NativePath native;
	error err = nativePath(path, &native);
	if (err != nil) {
		return err;
	}
	int descriptor = openAt(AT_FDCWD, native.text, O_RDONLY | O_DIRECTORY, 0);
	if (descriptor < 0) {
		return fileError(errno);
	}
	DIR* folder = openFolder(descriptor);
	if (folder == nil) {
		return fileError(errno);
	}
	DirEntryList entries = DirEntryListNew(allocator, (ListOptions){});
	charList names = charListNew(allocator, (ListOptions){});
	for (;;) {
		errno = 0;
		struct dirent* entry = readdir(folder);
		if (entry == nil) {
			if (errno != 0) {
				err = fileError(errno);
			}
			break;
		}
		if (isDotOrDotDot(entry->d_name)) {
			continue;
		}
		usize length = strlen(entry->d_name);
		DirEntry found = {{nil, length}, entryKind(folder, entry)};
		err = append(&entries, found);
		if (err == nil) {
			err = cframeworkListAppendMany(&names, sizeof(names), entry->d_name, length, 1, false, nil, cframeworkAllocationHere);
		}
		if (err != nil) {
			break;
		}
	}
	closedir(folder);
	if (err != nil) {
		DirEntryListDelete(&entries);
		charListDelete(&names);
		return err;
	}
	usize offset = 0;
	for (usize i = 0; i < entries.Length; i++) {
		entries.Data[i].Name.Data = names.Data + offset;
		offset += entries.Data[i].Name.Length;
	}
	if (entries.Length > 1) {
		qsort(entries.Data, entries.Length, sizeof(DirEntry), entryOrder);
	}
	listing->Entries = entries;
	listing->names = names;
	return nil;
}

void cframework_os_DeleteDirListing(DirListingRef listing) {
	Ensure(listing != nil);
	DirEntryListDelete(&listing->Entries);
	charListDelete(&listing->names);
}

// each missing folder from the top down; another thread or program may make one of them meanwhile
error cframework_os_MkdirAll(string path, FileOptions options) {
	NativePath native;
	error err = nativePath(path, &native);
	if (err != nil) {
		return err;
	}
	mode_t permissions = filePermissions(options.Permissions, true);
	if (mkdir(native.text, permissions) == 0) {
		return nil;
	}
	int code = errno;
	if (code == ENOENT) {
		for (usize i = 1; i < path.Length; i++) {
			if (native.text[i] != '/' || native.text[i - 1] == '/') {
				continue;
			}
			native.text[i] = 0;
			int status = mkdir(native.text, permissions);
			int failure = errno;
			bool there = status != 0 && isFolder(native.text);
			native.text[i] = '/';
			if (status != 0 && !there) {
				return failure == EEXIST ? os.ErrNotADir : fileError(failure);	// a file where a folder goes
			}
		}
		if (mkdir(native.text, permissions) == 0) {
			return nil;
		}
		code = errno;
	}
	if (code == EEXIST) {
		return isFolder(native.text) ? nil : os.ErrNotADir;
	}
	return fileError(code);
}

// a file with unlink; a folder, which must be empty, with rmdir
error cframework_os_Remove(string path) {
	NativePath native;
	error err = nativePath(path, &native);
	if (err != nil) {
		return err;
	}
	if (unlink(native.text) == 0) {
		return nil;
	}
	int code = errno;
	struct stat about;
	if ((code == EISDIR || code == EPERM) && lstat(native.text, &about) == 0 && S_ISDIR(about.st_mode)) {
		// a folder: Linux says EISDIR, macOS and the BSDs say EPERM
		if (rmdir(native.text) == 0) {
			return nil;
		}
		return errno == EEXIST ? os.ErrDirNotEmpty : fileError(errno);	// some systems say EEXIST for not empty
	}
	return fileError(code);
}

static error removeTreeAt(int parent, char const* name);

// empties a folder; takes its descriptor. Removing entries while reading the folder can make the reading skip
// some, so it reads again until a pass finds nothing left.
static error removeInside(int descriptor) {
	DIR* folder = openFolder(descriptor);
	if (folder == nil) {
		return fileError(errno);
	}
	error err = nil;
	bool removed = true;
	while (err == nil && removed) {
		removed = false;
		rewinddir(folder);
		for (;;) {
			errno = 0;
			struct dirent* entry = readdir(folder);
			if (entry == nil) {
				if (errno != 0) {
					err = fileError(errno);
				}
				break;
			}
			if (isDotOrDotDot(entry->d_name)) {
				continue;
			}
			err = removeTreeAt(dirfd(folder), entry->d_name);
			if (err != nil) {
				break;
			}
			removed = true;
		}
	}
	closedir(folder);
	return err;
}

// removes `name` inside the folder `parent`, with everything in it when it is a folder. Relative to the parent's
// descriptor, so the depth of the tree is no limit on the path length, and a link is removed itself, never followed.
static error removeTreeAt(int parent, char const* name) {
	if (unlinkat(parent, name, 0) == 0) {
		return nil;
	}
	int code = errno;
	if (code == ENOENT) {
		return nil;
	}
	if (code != EISDIR && code != EPERM) {
		return fileError(code);
	}
	int descriptor = openAt(parent, name, O_RDONLY | O_DIRECTORY | O_NOFOLLOW, 0);
	if (descriptor < 0) {
		if (errno == ENOENT) {
			return nil;
		}
		return fileError(errno == ENOTDIR ? code : errno);  // not a folder after all: the first refusal was real
	}
	error err = removeInside(descriptor);
	if (err != nil) {
		return err;
	}
	if (unlinkat(parent, name, AT_REMOVEDIR) == 0 || errno == ENOENT) {
		return nil;
	}
	return fileError(errno);
}

error cframework_os_RemoveAll(string path) {
	NativePath native;
	error err = nativePath(path, &native);
	if (err != nil) {
		return err;
	}
	return removeTreeAt(AT_FDCWD, native.text);
}

error cframework_os_Rename(string from, string to) {
	NativePath source;
	NativePath target;
	error err = nativePath(from, &source);
	if (err == nil) {
		err = nativePath(to, &target);
	}
	if (err != nil) {
		return err;
	}
	return rename(source.text, target.text) == 0 ? nil : fileError(errno);
}

error cframework_os_Getwd(AllocatorRef allocator, stringRef path) {
	Ensure(allocator != nil);
	Ensure(path != nil);
	*path = (string){nil, 0};
	NativePath native;
	if (getcwd(native.text, sizeof(native.text)) == nil) {
		return errno == ERANGE ? os.ErrNameTooLong : fileError(errno);
	}
	usize length = strlen(native.text);
	charArray copy = charArrayNew(allocator, length);
	if (copy.Length != length) {
		return errors.OutOfMemory;
	}
	memcpy(copy.Data, native.text, length);
	*path = (string){copy.Data, copy.Length};
	return nil;
}

#endif
