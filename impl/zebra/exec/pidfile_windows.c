#define WIN32_LEAN_AND_MEAN
#define UNICODE

#include <cframework/exec>
#include <cframework/memory>
#include <cframework/strings>

#if defined(cframework_os_windows)

#include <windows.h>

// held by a handle shared for reading only: another process can read the id, but not open the file to write, and the
// hold goes when the handle closes, which the process's end does however it ends
struct PidFile {
	AllocatorRef allocator;
	pointer cleanup;
	HANDLE handle;
	wchar_t* path;	 // to remove it
	usize pathSize;
};

enum { pathRoom = 4096 + 1 };  // cframework's paths are at most 4 KB of UTF-8, never more UTF-16 units than bytes

static void pidFileCleanup(pointer object) {
	PidFileRef pidFile = object;
	CloseHandle(pidFile->handle);
}

static error pidFileError(DWORD number) {
	switch (number) {
		case ERROR_SHARING_VIOLATION:
		case ERROR_LOCK_VIOLATION:
			return errors.AlreadyExists;
		case ERROR_FILE_NOT_FOUND:
		case ERROR_PATH_NOT_FOUND:
			return errors.NotFound;
		case ERROR_ACCESS_DENIED:
		case ERROR_WRITE_PROTECT:
			return errors.PermissionDenied;
		case ERROR_DISK_FULL:
		case ERROR_HANDLE_DISK_FULL:
			return errors.NoSpace;
		default:
			return errors.System;
	}
}

error cframework_exec_HoldPidFile(AllocatorRef allocator, string path, PidFileRefRef result) {
	Ensure(allocator != nil && result != nil && path.Length > 0);
	*result = nil;
	if (path.Length >= pathRoom || memchr(path.Data, 0, path.Length) != nil) {
		return errors.NotFound;
	}
	PidFileRef pidFile = NewValue(allocator, PidFile);
	if (pidFile == nil) {
		return errors.OutOfMemory;
	}
	pidFile->allocator = allocator;
	pidFile->pathSize = (usize)MultiByteToWideChar(CP_UTF8, 0, path.Data, (int)path.Length, nil, 0) + 1;
	pidFile->path = cframeworkAllocate(allocator, pidFile->pathSize, sizeof(wchar_t), alignof(wchar_t), cframeworkPackageSite("exec.HoldPidFile"));
	if (pidFile->path == nil) {
		DeleteValue(allocator, &pidFile);
		return errors.OutOfMemory;
	}
	MultiByteToWideChar(CP_UTF8, 0, path.Data, (int)path.Length, pidFile->path, (int)pidFile->pathSize);
	error err = nil;
	pidFile->handle = CreateFileW(pidFile->path, GENERIC_WRITE, FILE_SHARE_READ, nil, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nil);
	if (pidFile->handle == INVALID_HANDLE_VALUE) {
		err = pidFileError(GetLastError());
	} else {
		byte digits[24];
		StringBuilder id = strings.NewBuilderOf(NewArrayOf(byte, digits), nil, (StringBuilderOptions){});
		strings.AppendFormat(&id, "{}\r\n", FormatUint(GetCurrentProcessId()));
		string text = strings.Text(&id);
		DWORD written = 0;
		bool ok = SetEndOfFile(pidFile->handle) && WriteFile(pidFile->handle, text.Data, (DWORD)text.Length, &written, nil) &&
				  written == text.Length;
		err = ok ? nil : pidFileError(GetLastError());
	}
	err = err != nil ? err : memory.AddCleanup(allocator, pidFileCleanup, pidFile, &pidFile->cleanup);
	if (err != nil) {
		if (pidFile->handle != INVALID_HANDLE_VALUE) {
			CloseHandle(pidFile->handle);
		}
		cframeworkFree(allocator, pidFile->path, pidFile->pathSize, sizeof(wchar_t), alignof(wchar_t), cframeworkPackageSite("exec.HoldPidFile"));
		DeleteValue(allocator, &pidFile);
		return err;
	}
	*result = pidFile;
	return nil;
}

void cframework_exec_ReleasePidFile(PidFileRefRef reference) {
	Ensure(reference != nil);
	PidFileRef pidFile = *reference;
	if (pidFile == nil) {
		return;
	}
	memory.RemoveCleanup(pidFile->allocator, pidFile->cleanup);
	CloseHandle(pidFile->handle);
	DeleteFileW(pidFile->path);	 // a copy starting this very moment may hold it already: then it stays, as it should
	AllocatorRef allocator = pidFile->allocator;
	cframeworkFree(allocator, pidFile->path, pidFile->pathSize, sizeof(wchar_t), alignof(wchar_t), cframeworkPackageSite("exec.ReleasePidFile"));
	DeleteValue(allocator, &pidFile);
	*reference = nil;
}

#endif
