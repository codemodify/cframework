// O_CLOEXEC, O_NOFOLLOW, ftruncate, pwrite and flock (glibc hides them in strict C); asked for before any system header
#define _GNU_SOURCE
#if defined(__APPLE__)
#define _DARWIN_C_SOURCE
#endif

#include <cframework/exec>
#include <cframework/memory>
#include <cframework/strings>

#if defined(cframework_os_unix)

#include <errno.h>
#include <fcntl.h>
#include <sys/file.h>  // flock
#include <unistd.h>

// flock, not fcntl's locks: an flock belongs to the open file, so even a second hold in the same process is refused,
// and it goes when the descriptor closes, which the process's end does however it ends
struct PidFile {
	AllocatorRef allocator;
	pointer cleanup;
	int descriptor;
	charArray path;	 // terminated, to remove it
};

static void pidFileCleanup(pointer object) {
	PidFileRef pidFile = object;
	close(pidFile->descriptor);
}

static error pidFileError(int number) {
	switch (number) {
		case ENOENT:
		case ENOTDIR:
			return errors.NotFound;
		case EACCES:
		case EPERM:
		case EROFS:
			return errors.PermissionDenied;
		case ENOSPC:
			return errors.NoSpace;
		default:
			return errors.System;
	}
}

error cframework_exec_HoldPidFile(AllocatorRef allocator, string path, PidFileRefRef result) {
	Ensure(allocator != nil && result != nil && path.Length > 0);
	*result = nil;
	PidFileRef pidFile = NewValue(allocator, PidFile);
	if (pidFile == nil) {
		return errors.OutOfMemory;
	}
	pidFile->allocator = allocator;
	pidFile->path = strings.NewCString(allocator, path);
	if (pidFile->path.Data == nil) {
		DeleteValue(allocator, &pidFile);
		return errors.OutOfMemory;
	}
	error err = nil;
	pidFile->descriptor = open(pidFile->path.Data, O_RDWR | O_CREAT | O_CLOEXEC | O_NOFOLLOW, 0o644);
	if (pidFile->descriptor < 0) {
		err = pidFileError(errno);
	} else if (flock(pidFile->descriptor, LOCK_EX | LOCK_NB) != 0) {
		err = errno == EWOULDBLOCK ? errors.AlreadyExists : errors.System;
	} else {
		byte digits[24];
		StringBuilder id = strings.NewBuilderOf(NewArrayOf(byte, digits), nil, (StringBuilderOptions){});
		strings.AppendFormat(&id, "{}\n", FormatInt(getpid()));
		string text = strings.Text(&id);
		bool written = ftruncate(pidFile->descriptor, 0) == 0 && pwrite(pidFile->descriptor, text.Data, text.Length, 0) == (isize)text.Length;
		err = written ? nil : pidFileError(errno);
	}
	err = err != nil ? err : memory.AddCleanup(allocator, pidFileCleanup, pidFile, &pidFile->cleanup);
	if (err != nil) {
		if (pidFile->descriptor >= 0) {
			close(pidFile->descriptor);
		}
		strings.DeleteCString(allocator, &pidFile->path);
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
	unlink(pidFile->path.Data);	 // while still held, so no other copy's file is removed
	close(pidFile->descriptor);
	AllocatorRef allocator = pidFile->allocator;
	strings.DeleteCString(allocator, &pidFile->path);
	DeleteValue(allocator, &pidFile);
	*reference = nil;
}

#endif
