#define WIN32_LEAN_AND_MEAN
#define UNICODE

#include <cframework/concurrency/atomic>
#include <cframework/memory>
#include <cframework/os>
#include <cframework/path/filepath>
#include <cframework/strings>

#if defined(cframework_os_windows)

#include <windows.h>

#include <stdlib.h>	 // qsort
#include <wchar.h>	 // wcslen

// Paths arrive as UTF-8 with `/` and go to the OS as UTF-16 with `\`, in a buffer on the stack; a long absolute
// path (beyond the 260 characters of MAX_PATH) gets the `\\?\` prefix, which lifts the limit but turns off the OS's
// own clean-up of the path, so only clean paths get it. Files are opened with every sharing flag, so renaming and
// removing a file someone has open behaves as on unix. Permissions do not exist here and are ignored.

enum {
	pathLimit = 4096,				// cframework's limit, in UTF-8 bytes
	widePathSize = pathLimit + 8,	// UTF-16 needs no more units than UTF-8 has bytes; and the prefix
	largestCall = 1 << 30,
	probeSize = 4096,
	temporaryAttempts = 100,
};

typedef struct {
	wchar_t text[widePathSize];
} WidePath;

static bool isClean(string path) {
	for (usize i = 0; i + 1 < path.Length; i++) {
		if (path.Data[i] == '/' && path.Data[i + 1] == '.') {
			return false;  // "/./" or "/../" would reach the OS as they are
		}
	}
	return true;
}

static error widePath(string path, WidePath* wide) {
	if (path.Length >= pathLimit) {
		return os.ErrNameTooLong;
	}
	if (path.Length == 0 || memchr(path.Data, 0, path.Length) != nil) {
		return errors.NotFound;
	}
	usize at = 0;
	bool drive = path.Length >= 3 && path.Data[1] == ':' && (path.Data[2] == '/' || path.Data[2] == '\\');
	if (drive && path.Length >= MAX_PATH && isClean(path)) {
		memcpy(wide->text, L"\\\\?\\", 4 * sizeof(wchar_t));
		at = 4;
	}
	int length = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, path.Data, (int)path.Length, wide->text + at, (int)(widePathSize - at - 1));
	if (length <= 0) {
		return errors.NotFound;	 // not UTF-8: no file has that name
	}
	at += (usize)length;
	wide->text[at] = 0;
	for (usize i = 0; i < at; i++) {
		if (wide->text[i] == L'/') {
			wide->text[i] = L'\\';
		}
	}
	return nil;
}

static error fileError(DWORD code) {
	switch (code) {
	case ERROR_FILE_NOT_FOUND:
	case ERROR_PATH_NOT_FOUND:
	case ERROR_INVALID_NAME:
	case ERROR_BAD_NETPATH:
	case ERROR_INVALID_DRIVE:
		return errors.NotFound;
	case ERROR_FILE_EXISTS:
	case ERROR_ALREADY_EXISTS:
		return errors.AlreadyExists;
	case ERROR_ACCESS_DENIED:
	case ERROR_SHARING_VIOLATION:
	case ERROR_LOCK_VIOLATION:
	case ERROR_WRITE_PROTECT:
		return errors.PermissionDenied;
	case ERROR_DISK_FULL:
	case ERROR_HANDLE_DISK_FULL:
		return errors.NoSpace;
	case ERROR_DIRECTORY:
		return os.ErrNotADir;
	case ERROR_DIR_NOT_EMPTY:
		return os.ErrDirNotEmpty;
	case ERROR_FILENAME_EXCED_RANGE:
		return os.ErrNameTooLong;
	case ERROR_NOT_ENOUGH_MEMORY:
	case ERROR_OUTOFMEMORY:
		return errors.OutOfMemory;
	default:
		return errors.System;
	}
}

static DWORD attributesOf(WidePath const* path) { return GetFileAttributesW(path->text); }

static bool isFolder(WidePath const* path) {
	DWORD attributes = attributesOf(path);
	return attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
}

// Windows says "path not found" where unix says "not a folder": when a part of the path is a file. The parents are
// looked at, from the nearest, until one exists: a file there is reported as unix would.
static error missingOrNotAFolder(string path, DWORD code) {
	if (code != ERROR_PATH_NOT_FOUND && code != ERROR_FILE_NOT_FOUND && code != ERROR_DIRECTORY && code != ERROR_INVALID_NAME) {
		return fileError(code);
	}
	for (string parent = filepath.Dir(path); parent.Length > 0 && !strings.Equal(parent, NewStringOf(".")); parent = filepath.Dir(parent)) {
		WidePath wide;
		if (widePath(parent, &wide) != nil) {
			break;
		}
		DWORD attributes = attributesOf(&wide);
		if (attributes != INVALID_FILE_ATTRIBUTES) {
			return (attributes & FILE_ATTRIBUTE_DIRECTORY) != 0 ? errors.NotFound : os.ErrNotADir;
		}
		if (parent.Length <= 3) {
			break;	// "/", "C:" or "C:/": nothing above
		}
	}
	return fileError(code);
}

// what to say when opening failed: a folder refuses to open as a file, with "access denied" or, written with a
// trailing slash, with "path not found"
static error openError(string original, WidePath const* path) {
	DWORD code = GetLastError();
	if (isFolder(path)) {
		return os.ErrIsADir;
	}
	return missingOrNotAFolder(original, code);
}

static error readFully(HANDLE handle, byteRef data, usize length, usizeRef filled) {
	*filled = 0;
	while (*filled < length) {
		usize left = length - *filled;
		DWORD got = 0;
		if (!ReadFile(handle, data + *filled, (DWORD)(left < largestCall ? left : largestCall), &got, nil)) {
			DWORD code = GetLastError();
			if (code == ERROR_BROKEN_PIPE || code == ERROR_HANDLE_EOF) {
				break;	// the other end of a pipe has closed: the end
			}
			return fileError(code);
		}
		if (got == 0) {
			break;
		}
		*filled += got;
	}
	return nil;
}

static error writeFully(HANDLE handle, byte const* data, usize length) {
	while (length > 0) {
		DWORD written = 0;
		if (!WriteFile(handle, data, (DWORD)(length < largestCall ? length : largestCall), &written, nil)) {
			return fileError(GetLastError());
		}
		if (written == 0) {
			return errors.System;
		}
		data += written;
		length -= written;
	}
	return nil;
}

static HANDLE openFile(WidePath const* path, DWORD access, DWORD disposition, DWORD flags) {
	return CreateFileW(path->text, access, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nil, disposition, flags, nil);
}

// ~~~~ whole files, as on unix: exactly the size the OS says, then one more read to be sure of the end

static error readToTheEnd(AllocatorRef allocator, HANDLE handle, usize expected, byteArrayRef contents) {
	byteArray exact = byteArrayNew(allocator, expected);
	if (exact.Length != expected) {
		return errors.OutOfMemory;
	}
	usize filled;
	error err = readFully(handle, exact.Data, expected, &filled);
	byte probe[probeSize];
	usize probed = 0;
	if (err == nil && filled == expected) {
		err = readFully(handle, probe, sizeof(probe), &probed);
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
			err = readFully(handle, probe, sizeof(probe), &probed);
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
	WidePath wide;
	error err = widePath(path, &wide);
	if (err != nil) {
		return err;
	}
	HANDLE handle = openFile(&wide, GENERIC_READ, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL);
	if (handle == INVALID_HANDLE_VALUE) {
		return openError(path, &wide);
	}
	LARGE_INTEGER size;
	if (!GetFileSizeEx(handle, &size)) {
		err = fileError(GetLastError());
	} else if ((uint64)size.QuadPart > usizeMax) {
		err = errors.OutOfMemory;
	} else {
		err = readToTheEnd(allocator, handle, (usize)size.QuadPart, contents);
	}
	CloseHandle(handle);
	return err;
}

static AtomicUint32 temporaryCounter;

error cframework_os_WriteFile(string path, byteArrayMC contents, FileOptions options) {
	(void)options;
	WidePath wide;
	error err = widePath(path, &wide);
	if (err != nil) {
		return err;
	}
	WidePath temporary;
	HANDLE handle = INVALID_HANDLE_VALUE;
	for (int32 attempt = 0; handle == INVALID_HANDLE_VALUE; attempt++) {
		byte storage[pathLimit + 64];
		StringBuilder name = strings.NewBuilderOf(NewArrayOf(byte, storage), nil, (StringBuilderOptions){});
		strings.AppendFormat(&name, "{}.{}-{}.tmp", FormatString(path), FormatUint(GetCurrentProcessId()), FormatUint(atomic.AddUint32(&temporaryCounter, 1)));
		if (strings.Full(&name) || widePath(strings.Text(&name), &temporary) != nil) {
			return os.ErrNameTooLong;
		}
		handle = openFile(&temporary, GENERIC_WRITE, CREATE_NEW, FILE_ATTRIBUTE_NORMAL);
		if (handle == INVALID_HANDLE_VALUE && (GetLastError() != ERROR_FILE_EXISTS || attempt == temporaryAttempts)) {
			return openError(path, &temporary);
		}
	}
	err = writeFully(handle, contents.Data, contents.Length);
	if (!CloseHandle(handle) && err == nil) {
		err = fileError(GetLastError());
	}
	if (err == nil && !MoveFileExW(temporary.text, wide.text, MOVEFILE_REPLACE_EXISTING)) {
		DWORD code = GetLastError();
		err = code == ERROR_ACCESS_DENIED && isFolder(&wide) ? os.ErrIsADir : fileError(code);
	}
	if (err != nil) {
		DeleteFileW(temporary.text);
	}
	return err;
}

// ~~~~ open files

struct File {
	HANDLE handle;
	AllocatorRef allocator;
	pointer cleanup;
};

static void fileCleanup(pointer object) {
	FileRef file = object;
	CloseHandle(file->handle);
}

// the three every process starts with; their handles are asked for each time, as a program may change them
static File standardFiles[3];

static FileRef standardFile(int which, DWORD name) {
	standardFiles[which].handle = GetStdHandle(name);
	return &standardFiles[which];
}

FileRef cframework_os_Stdin(void) { return standardFile(0, STD_INPUT_HANDLE); }
FileRef cframework_os_Stdout(void) { return standardFile(1, STD_OUTPUT_HANDLE); }
FileRef cframework_os_Stderr(void) { return standardFile(2, STD_ERROR_HANDLE); }

error cframework_os_Open(AllocatorRef allocator, FileRefRef file, string path, FileOpen how, FileOptions options) {
	Ensure(allocator != nil);
	Ensure(file != nil);
	Ensure(how >= os.ForReading && how <= os.ForWritingNew);
	(void)options;
	*file = nil;
	WidePath wide;
	error err = widePath(path, &wide);
	if (err != nil) {
		return err;
	}
	DWORD access = GENERIC_READ;
	DWORD disposition = OPEN_EXISTING;
	switch (how) {
	case cframework_os_ForReading:
		break;
	case cframework_os_ForWriting:
		access = GENERIC_WRITE;
		disposition = CREATE_ALWAYS;
		break;
	case cframework_os_ForAppending:
		access = FILE_APPEND_DATA;
		disposition = OPEN_ALWAYS;
		break;
	case cframework_os_ForWritingNew:
		access = GENERIC_WRITE;
		disposition = CREATE_NEW;
		break;
	}
	FileRef opened = cframeworkAllocate(allocator, 1, sizeof(File), alignof(File), cframeworkAllocationHere);
	if (opened == nil) {
		return errors.OutOfMemory;
	}
	opened->allocator = allocator;
	opened->handle = openFile(&wide, access, disposition, FILE_ATTRIBUTE_NORMAL);
	if (opened->handle == INVALID_HANDLE_VALUE) {
		err = openError(path, &wide);
	} else if (memory.AddCleanup(allocator, fileCleanup, opened, &opened->cleanup) != nil) {
		CloseHandle(opened->handle);
		err = errors.OutOfMemory;
	}
	if (err != nil) {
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
	CloseHandle(deleting->handle);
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
	DWORD got = 0;
	if (!ReadFile(file->handle, into.Data, (DWORD)(into.Length < largestCall ? into.Length : largestCall), &got, nil)) {
		DWORD code = GetLastError();
		return code == ERROR_BROKEN_PIPE || code == ERROR_HANDLE_EOF ? nil : fileError(code);
	}
	*count = got;
	return nil;
}

error cframework_os_Write(FileRef file, byteArrayMC data) {
	Ensure(file != nil);
	return writeFully(file->handle, data.Data, data.Length);
}

error cframework_os_Sync(FileRef file) {
	Ensure(file != nil);
	return FlushFileBuffers(file->handle) ? nil : fileError(GetLastError());
}

// ~~~~ information: the times are in 100-nanosecond steps since 1601

static int64 const ticksFrom1601To1970 = 116444736000000000LL;

static Time timeOf(FILETIME when) {
	int64 ticks = (int64)(((uint64)when.dwHighDateTime << 32) | when.dwLowDateTime);
	Time time = {(ticks - ticksFrom1601To1970) * 100};
	return time;
}

static FileKind kindOf(DWORD attributes, DWORD reparseTag) {
	if ((attributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0 && reparseTag == IO_REPARSE_TAG_SYMLINK) {
		return os.KindLink;
	}
	if ((attributes & FILE_ATTRIBUTE_DIRECTORY) != 0) {
		return os.KindDir;
	}
	if ((attributes & FILE_ATTRIBUTE_DEVICE) != 0) {
		return os.KindOther;
	}
	return os.KindFile;
}

error cframework_os_Stat(string path, FileInfoRef info) {
	Ensure(info != nil);
	*info = (FileInfo){};
	WidePath wide;
	error err = widePath(path, &wide);
	if (err != nil) {
		return err;
	}
	// backup semantics open folders too; links are followed, as on unix
	HANDLE handle = openFile(&wide, 0, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS);
	if (handle == INVALID_HANDLE_VALUE) {
		return missingOrNotAFolder(path, GetLastError());
	}
	BY_HANDLE_FILE_INFORMATION about;
	if (!GetFileInformationByHandle(handle, &about)) {
		err = fileError(GetLastError());
	} else {
		info->Kind = kindOf(about.dwFileAttributes & ~(DWORD)FILE_ATTRIBUTE_REPARSE_POINT, 0);
		info->Size = ((uint64)about.nFileSizeHigh << 32) | about.nFileSizeLow;
		info->Modified = timeOf(about.ftLastWriteTime);
		info->Identity = (FileIdentity){about.dwVolumeSerialNumber, ((uint64)about.nFileIndexHigh << 32) | about.nFileIndexLow};
	}
	CloseHandle(handle);
	return err;
}

// ~~~~ folders

static bool isDotOrDotDot(wchar_t const* name) { return name[0] == L'.' && (name[1] == 0 || (name[1] == L'.' && name[2] == 0)); }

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

// "<path>\*", for FindFirstFile
static error pattern(WidePath const* folder, WidePath* all) {
	usize length = wcslen(folder->text);
	if (length + 3 > widePathSize) {
		return os.ErrNameTooLong;
	}
	memcpy(all->text, folder->text, length * sizeof(wchar_t));
	if (length > 0 && all->text[length - 1] != L'\\') {
		all->text[length++] = L'\\';
	}
	all->text[length++] = L'*';
	all->text[length] = 0;
	return nil;
}

error cframework_os_ReadDir(AllocatorRef allocator, string path, DirListingRef listing) {
	Ensure(allocator != nil);
	Ensure(listing != nil);
	*listing = (DirListing){};
	WidePath wide;
	WidePath all;
	error err = widePath(path, &wide);
	err = err != nil ? err : pattern(&wide, &all);
	if (err != nil) {
		return err;
	}
	WIN32_FIND_DATAW found;
	HANDLE search = FindFirstFileExW(all.text, FindExInfoBasic, &found, FindExSearchNameMatch, nil, FIND_FIRST_EX_LARGE_FETCH);
	if (search == INVALID_HANDLE_VALUE) {
		DWORD code = GetLastError();
		DWORD attributes = attributesOf(&wide);
		bool file = attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_DIRECTORY) == 0;
		return file ? os.ErrNotADir : fileError(code);
	}
	DirEntryList entries = DirEntryListNew(allocator, (ListOptions){});
	charList names = charListNew(allocator, (ListOptions){});
	do {
		if (isDotOrDotDot(found.cFileName)) {
			continue;
		}
		char name[MAX_PATH * 4];
		int length = WideCharToMultiByte(CP_UTF8, 0, found.cFileName, -1, name, sizeof(name), nil, nil);
		if (length <= 1) {
			continue;  // not representable: never the case for names Windows itself accepts
		}
		DirEntry entry = {{nil, (usize)length - 1}, kindOf(found.dwFileAttributes, found.dwReserved0)};
		err = append(&entries, entry);
		if (err == nil) {
			err = cframeworkListAppendMany(&names, sizeof(names), name, (usize)length - 1, 1, false, nil, cframeworkAllocationHere);
		}
	} while (err == nil && FindNextFileW(search, &found));
	DWORD ended = GetLastError();
	FindClose(search);
	if (err == nil && ended != ERROR_NO_MORE_FILES) {
		err = fileError(ended);
	}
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

error cframework_os_MkdirAll(string path, FileOptions options) {
	(void)options;
	WidePath wide;
	error err = widePath(path, &wide);
	if (err != nil) {
		return err;
	}
	if (CreateDirectoryW(wide.text, nil)) {
		return nil;
	}
	DWORD code = GetLastError();
	if (code == ERROR_PATH_NOT_FOUND) {
		// each missing folder from the top down; a drive ("C:") and the start of a share are not made
		usize start = path.Length > 2 && path.Data[1] == ':' ? 3 : 1;
		for (usize i = start; i < path.Length; i++) {
			if (path.Data[i] != '/' && path.Data[i] != '\\') {
				continue;
			}
			WidePath part;
			if (widePath(part(path, 0, i), &part) == nil && !CreateDirectoryW(part.text, nil)) {
				DWORD failure = GetLastError();
				if (failure != ERROR_ALREADY_EXISTS) {
					return fileError(failure);
				}
				if (!isFolder(&part)) {
					return os.ErrNotADir;
				}
			}
		}
		if (CreateDirectoryW(wide.text, nil)) {
			return nil;
		}
		code = GetLastError();
	}
	if (code == ERROR_ALREADY_EXISTS) {
		return isFolder(&wide) ? nil : os.ErrNotADir;
	}
	return fileError(code);
}

// a file with DeleteFileW; a folder, which must be empty, with RemoveDirectoryW
error cframework_os_Remove(string path) {
	WidePath wide;
	error err = widePath(path, &wide);
	if (err != nil) {
		return err;
	}
	if (DeleteFileW(wide.text)) {
		return nil;
	}
	DWORD code = GetLastError();
	if (code == ERROR_ACCESS_DENIED && isFolder(&wide)) {
		return RemoveDirectoryW(wide.text) ? nil : fileError(GetLastError());
	}
	return fileError(code);
}

// a link (or junction) is removed itself, never followed
static error removeTreeAt(WidePath* path) {
	DWORD attributes = attributesOf(path);
	if (attributes == INVALID_FILE_ATTRIBUTES) {
		DWORD code = GetLastError();
		return code == ERROR_FILE_NOT_FOUND || code == ERROR_PATH_NOT_FOUND ? nil : fileError(code);
	}
	bool folder = (attributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
	bool link = (attributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0;
	if (folder && !link) {
		WidePath all;
		error err = pattern(path, &all);
		if (err != nil) {
			return err;
		}
		WIN32_FIND_DATAW found;
		HANDLE search = FindFirstFileExW(all.text, FindExInfoBasic, &found, FindExSearchNameMatch, nil, 0);
		if (search != INVALID_HANDLE_VALUE) {
			usize length = wcslen(path->text);
			do {
				if (isDotOrDotDot(found.cFileName)) {
					continue;
				}
				usize name = wcslen(found.cFileName);
				if (length + 1 + name + 1 > widePathSize) {
					err = os.ErrNameTooLong;
					break;
				}
				WidePath inside;
				memcpy(inside.text, path->text, length * sizeof(wchar_t));
				inside.text[length] = L'\\';
				memcpy(inside.text + length + 1, found.cFileName, (name + 1) * sizeof(wchar_t));
				err = removeTreeAt(&inside);
			} while (err == nil && FindNextFileW(search, &found));
			FindClose(search);
		}
		if (err != nil) {
			return err;
		}
	}
	if (attributes & FILE_ATTRIBUTE_READONLY) {
		SetFileAttributesW(path->text, attributes & ~(DWORD)FILE_ATTRIBUTE_READONLY);
	}
	BOOL removed = folder ? RemoveDirectoryW(path->text) : DeleteFileW(path->text);
	if (!removed) {
		DWORD code = GetLastError();
		return code == ERROR_FILE_NOT_FOUND || code == ERROR_PATH_NOT_FOUND ? nil : fileError(code);
	}
	return nil;
}

error cframework_os_RemoveAll(string path) {
	WidePath wide;
	error err = widePath(path, &wide);
	return err != nil ? err : removeTreeAt(&wide);
}

error cframework_os_Rename(string from, string to) {
	WidePath source;
	WidePath target;
	error err = widePath(from, &source);
	err = err != nil ? err : widePath(to, &target);
	if (err != nil) {
		return err;
	}
	return MoveFileExW(source.text, target.text, MOVEFILE_REPLACE_EXISTING) ? nil : fileError(GetLastError());
}

error cframework_os_Getwd(AllocatorRef allocator, stringRef path) {
	Ensure(allocator != nil);
	Ensure(path != nil);
	*path = (string){nil, 0};
	WidePath wide;
	DWORD length = GetCurrentDirectoryW(widePathSize, wide.text);
	if (length == 0 || length >= widePathSize) {
		return length == 0 ? fileError(GetLastError()) : os.ErrNameTooLong;
	}
	int bytes = WideCharToMultiByte(CP_UTF8, 0, wide.text, (int)length, nil, 0, nil, nil);
	charArray copy = charArrayNew(allocator, bytes > 0 ? (usize)bytes : 0);
	if (bytes <= 0 || copy.Length != (usize)bytes) {
		return errors.OutOfMemory;
	}
	WideCharToMultiByte(CP_UTF8, 0, wide.text, (int)length, copy.Data, bytes, nil, nil);
	for (usize i = 0; i < copy.Length; i++) {
		if (copy.Data[i] == '\\') {
			copy.Data[i] = '/';	 // cframework's paths use `/` everywhere
		}
	}
	*path = (string){copy.Data, copy.Length};
	return nil;
}

#endif
