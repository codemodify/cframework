// posix_spawn's folder action, pipe2, waitid and the environment need more than strict C99 shows; macOS keeps its
// spawn extensions behind its own switch. Asked for before any system header.
#define _GNU_SOURCE
#define _DARWIN_C_SOURCE

#include <cframework/chrono>
#include <cframework/exec>
#include <cframework/memory>

#include <stdckdint.h>  // checked arithmetic: a size that would overflow is caught, not wrapped

#if defined(cframework_os_unix)

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <spawn.h>
#include <stdlib.h>	 // getenv
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#if defined(cframework_os_freebsd)
#include <sys/param.h>	// __FreeBSD_version
#endif

extern char** environ;	// this process's environment, which children inherit

// Programs start through posix_spawn, which does not copy this process's memory as fork does: the build system
// is large and starts many compilers. Changing the child's folder needs a newer spawn action; where the C library
// lacks it, and under `cframework_test_fallbacks`, the start goes through fork and exec instead.
#if defined(cframework_test_fallbacks)
#define processSpawns 0
#define processSpawnSetsFolder 0
#elif defined(__GLIBC__)  // glibc 2.29; uClibc also says __GLIBC__, with an old version
#define processSpawnSetsFolder (__GLIBC__ > 2 || (__GLIBC__ == 2 && __GLIBC_MINOR__ >= 29))
#elif defined(cframework_os_linux) || defined(cframework_os_darwin)  // musl 1.1.24, macOS 10.15
#define processSpawnSetsFolder 1
#elif defined(cframework_os_freebsd)
#define processSpawnSetsFolder (__FreeBSD_version >= 1301000)
#else
#define processSpawnSetsFolder 0
#endif
#if !defined(processSpawns)
#define processSpawns 1
#endif

enum {
	nativePathSize = 4096,				  // with the terminating zero: Linux's PATH_MAX
	defaultOutputLimit = 4 * 1024 * 1024,
	readSize = 4096,					  // bytes per read of the output
	quietCheck = 100,					  // ms: how often a quiet output pipe checks whether the process has ended
};

static Duration const longestPause = 20 * chrono.Millisecond;	// between checks of a timed wait for the end

// a captured output: standard output (or both together), or standard error when they are captured apart
typedef struct {
	int pipe;		// the reading end; -1 when not captured, or once it is done
	charList kept;	// what came through it, up to the limit
} Stream;

struct Process {
	pid_t id;
	Stream streams[2];
	usize limit;
	bool lost;			// some output could not be kept: out of memory
	bool given;			// the captured output went to a wait
	pthread_mutex_t lock;  // ProcessStop and the collecting of the end: once collected, the id may be reused
	bool ended;			   // its end has been collected; under `lock`
	int32 exitCode;
	int32 signal;
	AllocatorRef allocator;
	pointer cleanup;
};

static error processError(int code) {
	switch (code) {
	case ENOENT:
	case ENOTDIR:
		return errors.NotFound;
	case EACCES:
	case EPERM:
		return errors.PermissionDenied;
	case ENOMEM:
	case EAGAIN:
		return errors.OutOfMemory;	// out of memory, or of processes
	default:
		return errors.System;
	}
}

static bool holdsZero(string text) { return text.Length > 0 && memchr(text.Data, 0, text.Length) != nil; }

// copies text and a terminating zero; an empty string may have no data at all
static char* copyText(char* to, string text) {
	if (text.Length > 0) {
		memcpy(to, text.Data, text.Length);
	}
	to[text.Length] = 0;
	return to + text.Length + 1;
}

// the text as the OS wants it, zero-terminated; a zero byte inside cannot be passed on
static error nativeText(string text, char* native, usize size) {
	if (text.Length >= size) {
		return errors.NotFound;	 // no file has a name that long
	}
	if (holdsZero(text)) {
		return errors.NotSupported;
	}
	copyText(native, text);
	return nil;
}

static bool hasSlash(string text) { return text.Length > 0 && memchr(text.Data, '/', text.Length) != nil; }

// ~~~~ finding the program

static bool isRunnable(char const* path, bool* denied) {
	struct stat about;
	if (stat(path, &about) != 0 || !S_ISREG(about.st_mode)) {
		return false;
	}
	if (access(path, X_OK) != 0) {
		*denied = true;
		return false;
	}
	return true;
}

// A name with a `/` is used as it is; any other is looked for in each folder of PATH in turn, an empty entry
// meaning the current folder, as the shell does. Without PATH, the folders the C library uses.
static error findProgram(string name, char* found) {
	if (name.Length == 0) {
		return errors.NotFound;
	}
	if (hasSlash(name)) {
		return nativeText(name, found, nativePathSize);
	}
	if (holdsZero(name)) {
		return errors.NotSupported;
	}
	char const* folders = getenv("PATH");
	if (folders == nil) {
		folders = "/usr/bin:/bin";
	}
	bool denied = false;
	for (char const* start = folders;;) {
		char const* end = strchr(start, ':');
		usize length = end != nil ? (usize)(end - start) : strlen(start);
		char const* folder = length > 0 ? start : ".";
		usize folderLength = length > 0 ? length : 1;
		if (folderLength + 1 + name.Length < nativePathSize) {
			memcpy(found, folder, folderLength);
			found[folderLength] = '/';
			memcpy(found + folderLength + 1, name.Data, name.Length);
			found[folderLength + 1 + name.Length] = 0;
			if (isRunnable(found, &denied)) {
				return nil;
			}
		}
		if (end == nil) {
			break;
		}
		start = end + 1;
	}
	return denied ? errors.PermissionDenied : errors.NotFound;
}

error cframework_exec_LookPath(AllocatorRef allocator, string name, stringRef path) {
	Ensure(allocator != nil);
	Ensure(path != nil);
	*path = (string){nil, 0};
	char found[nativePathSize];
	error err = findProgram(name, found);
	if (err != nil) {
		return err;
	}
	bool denied = false;
	if (!isRunnable(found, &denied)) {
		return denied ? errors.PermissionDenied : errors.NotFound;
	}
	usize length = strlen(found);
	charArray copy = charArrayNew(allocator, length);
	if (copy.Length != length) {
		return errors.OutOfMemory;
	}
	memcpy(copy.Data, found, length);
	*path = (string){copy.Data, copy.Length};
	return nil;
}

// ~~~~ what the OS gets: the arguments and the environment as zero-terminated strings, in one allocation

typedef struct {
	char** arguments;
	char** environment;	 // nil: this process's own
	pointer memory;
	usize size;
} Launch;

static usize nameLength(string entry) {
	char const* equals = memchr(entry.Data, '=', entry.Length);
	return (usize)(equals - entry.Data);
}

// whether an inherited "NAME=value" is replaced by one of the options' entries
static bool replaced(char const* inherited, stringArrayMC entries) {
	for (usize i = 0; i < entries.Length; i++) {
		string entry = entries.Data[i];
		usize length = nameLength(entry);
		if (strncmp(inherited, entry.Data, length) == 0 && inherited[length] == '=') {
			return true;
		}
	}
	return false;
}

static error launchNew(AllocatorRef allocator, ProcessOptions options, Launch* launch) {
	*launch = (Launch){};
	stringArrayMC arguments = options.Arguments;
	stringArrayMC entries = options.Environment;
	usize inherited = 0;
	if (entries.Length > 0) {
		for (char** entry = environ; *entry != nil; entry++) {
			inherited++;
		}
	}
	usize pointers = arguments.Length + 1 + (entries.Length > 0 ? inherited + entries.Length + 1 : 0);
	usize bytes = 0;
	for (usize i = 0; i < arguments.Length; i++) {
		if (holdsZero(arguments.Data[i])) {
			return errors.NotSupported;
		}
		bytes += arguments.Data[i].Length + 1;
	}
	for (usize i = 0; i < entries.Length; i++) {
		Ensure(entries.Data[i].Length > 0 && memchr(entries.Data[i].Data, '=', entries.Data[i].Length) != nil);
		if (holdsZero(entries.Data[i])) {
			return errors.NotSupported;
		}
		bytes += entries.Data[i].Length + 1;
	}
	if (ckd_mul(&launch->size, pointers, sizeof(char*)) || ckd_add(&launch->size, launch->size, bytes)) {
		return errors.OutOfMemory;
	}
	launch->memory = cframeworkAllocate(allocator, 1, launch->size, alignof(char*), cframeworkAllocationHere);
	if (launch->memory == nil) {
		return errors.OutOfMemory;
	}

	char** table = launch->memory;
	char* text = (char*)(table + pointers);
	launch->arguments = table;
	for (usize i = 0; i < arguments.Length; i++) {
		*table++ = text;
		text = copyText(text, arguments.Data[i]);
	}
	*table++ = nil;
	if (entries.Length > 0) {
		launch->environment = table;
		for (char** entry = environ; *entry != nil; entry++) {
			if (!replaced(*entry, entries)) {
				*table++ = *entry;
			}
		}
		for (usize i = 0; i < entries.Length; i++) {
			*table++ = text;
			text = copyText(text, entries.Data[i]);
		}
		*table = nil;
	}
	return nil;
}

static void launchDelete(AllocatorRef allocator, Launch* launch) {
	cframeworkFree(allocator, launch->memory, 1, launch->size, alignof(char*), cframeworkAllocationHere);
}

// ~~~~ starting

// both ends close-on-exec, so no other program started meanwhile, from any thread, inherits them; macOS has no
// pipe2, and relies on its spawn closing everything it is not told to keep
static int pipeNew(int ends[2]) {
#if defined(cframework_os_darwin)
	if (pipe(ends) != 0) {
		return -1;
	}
	fcntl(ends[0], F_SETFD, FD_CLOEXEC);
	fcntl(ends[1], F_SETFD, FD_CLOEXEC);
	return 0;
#else
	return pipe2(ends, O_CLOEXEC);
#endif
}

#if !defined(NSIG)
#define NSIG 65
#endif

static bool capturing(ProcessOutput output) { return output == exec.OutputCapture || output == exec.OutputCaptureSeparately; }

// `writing`: the pipes' writing ends for standard output and standard error; the same one when captured together
static error spawnStart(char const* program, char** arguments, char** environment, char const* folder, ProcessOutput output,
						int const writing[2], pid_t* id) {
	posix_spawn_file_actions_t actions;
	posix_spawnattr_t attributes;
	if (posix_spawn_file_actions_init(&actions) != 0) {
		return errors.OutOfMemory;
	}
	if (posix_spawnattr_init(&attributes) != 0) {
		posix_spawn_file_actions_destroy(&actions);
		return errors.OutOfMemory;
	}
	int status = 0;
#if processSpawnSetsFolder
	if (folder != nil) {
		status = posix_spawn_file_actions_addchdir_np(&actions, folder);
	}
#else
	(void)folder;
#endif
	if (status == 0) {
		status = posix_spawn_file_actions_addopen(&actions, 0, "/dev/null", O_RDONLY, 0);
	}
	if (status == 0 && output == exec.OutputDiscard) {
		status = posix_spawn_file_actions_addopen(&actions, 1, "/dev/null", O_WRONLY, 0);
		if (status == 0) {
			status = posix_spawn_file_actions_adddup2(&actions, 1, 2);
		}
	}
	if (status == 0 && capturing(output)) {
		status = posix_spawn_file_actions_adddup2(&actions, writing[0], 1);
		if (status == 0) {
			status = posix_spawn_file_actions_adddup2(&actions, writing[1], 2);
		}
	}
	short flags = POSIX_SPAWN_SETSIGDEF | POSIX_SPAWN_SETSIGMASK;
#if defined(cframework_os_darwin)
	flags |= POSIX_SPAWN_CLOEXEC_DEFAULT;  // nothing is inherited unless named, so pipes made without pipe2 are safe
	if (status == 0 && output == exec.OutputInherit) {
		status = posix_spawn_file_actions_addinherit_np(&actions, 1);
		if (status == 0) {
			status = posix_spawn_file_actions_addinherit_np(&actions, 2);
		}
	}
#endif
	sigset_t everything;
	sigset_t nothing;
	sigfillset(&everything);
	sigdelset(&everything, SIGKILL);
	sigdelset(&everything, SIGSTOP);
	sigemptyset(&nothing);
	if (status == 0) {
		status = posix_spawnattr_setsigdefault(&attributes, &everything);
	}
	if (status == 0) {
		status = posix_spawnattr_setsigmask(&attributes, &nothing);
	}
	if (status == 0) {
		status = posix_spawnattr_setflags(&attributes, flags);
	}
	if (status == 0) {
		status = posix_spawn(id, program, &actions, &attributes, arguments, environment != nil ? environment : environ);
	}
	posix_spawnattr_destroy(&attributes);
	posix_spawn_file_actions_destroy(&actions);
	return status == 0 ? nil : processError(status);
}

// the child side of fork: only calls that are safe between fork and exec in a program with threads
[[noreturn]] static void forkChild(char const* program, char** arguments, char** environment, char const* folder,
									  ProcessOutput output, int const writing[2], int report) {
	struct sigaction standard;
	memset(&standard, 0, sizeof(standard));
	standard.sa_handler = SIG_DFL;
	for (int number = 1; number < NSIG; number++) {
		sigaction(number, &standard, nil);	// fails harmlessly for the few that cannot change
	}
	sigset_t nothing;
	sigemptyset(&nothing);
	sigprocmask(SIG_SETMASK, &nothing, nil);
	int empty = open("/dev/null", O_RDWR);
	int code = 0;
	if (empty < 0 || dup2(empty, 0) < 0) {
		code = errno;
	}
	if (code == 0 && output == exec.OutputDiscard && (dup2(empty, 1) < 0 || dup2(empty, 2) < 0)) {
		code = errno;
	}
	if (code == 0 && capturing(output) && (dup2(writing[0], 1) < 0 || dup2(writing[1], 2) < 0)) {
		code = errno;
	}
	if (code == 0 && folder != nil && chdir(folder) != 0) {
		code = errno;
	}
	if (code == 0) {
		execve(program, arguments, environment != nil ? environment : environ);
		code = errno;
	}
	ssize_t written = write(report, &code, sizeof(code));
	(void)written;
	_exit(127);
}

// fork and exec, with a close-on-exec pipe that carries exec's error back: it closes with nothing in it when the
// program has started. Signals are held while forking, so none runs this program's handlers in the child.
static error forkStart(char const* program, char** arguments, char** environment, char const* folder, ProcessOutput output,
					   int const writing[2], pid_t* id) {
	int report[2];
	if (pipeNew(report) != 0) {
		return processError(errno);
	}
	sigset_t everything;
	sigset_t before;
	sigfillset(&everything);
	pthread_sigmask(SIG_SETMASK, &everything, &before);
	pid_t child = fork();
	if (child == 0) {
		forkChild(program, arguments, environment, folder, output, writing, report[1]);
	}
	int forkError = errno;
	pthread_sigmask(SIG_SETMASK, &before, nil);
	close(report[1]);
	if (child < 0) {
		close(report[0]);
		return processError(forkError);
	}
	int code = 0;
	ssize_t got;
	do {
		got = read(report[0], &code, sizeof(code));
	} while (got < 0 && errno == EINTR);
	close(report[0]);
	if (got == sizeof(code)) {
		int status;
		while (waitpid(child, &status, 0) < 0 && errno == EINTR) {
		}
		return processError(code);
	}
	*id = child;
	return nil;
}

// ~~~~ collecting the end

static void processRecord(ProcessRef process, int status) {
	if (WIFEXITED(status)) {
		process->exitCode = WEXITSTATUS(status);
		process->signal = 0;
	} else if (WIFSIGNALED(status)) {
		process->signal = WTERMSIG(status);
		process->exitCode = 128 + process->signal;
	}
}

// whether it has ended, without collecting the end: the id stays reserved, so ProcessStop cannot reach another
// program that later gets the same id
static bool processHasEnded(ProcessRef process, bool wait) {
	siginfo_t info;
	memset(&info, 0, sizeof(info));
	int status;
	do {
		status = waitid(P_PID, (id_t)process->id, &info, WEXITED | WNOWAIT | (wait ? 0 : WNOHANG));
	} while (status != 0 && errno == EINTR);
	return status == 0 && info.si_pid == process->id;
}

// collects the end of a process that has ended
static void processCollectEnd(ProcessRef process) {
	pthread_mutex_lock(&process->lock);
	if (!process->ended) {
		int status = 0;
		pid_t got;
		do {
			got = waitpid(process->id, &status, 0);
		} while (got < 0 && errno == EINTR);
		processRecord(process, status);
		process->ended = true;
	}
	pthread_mutex_unlock(&process->lock);
}

static void processKeep(ProcessRef process, Stream* stream, char const* data, usize length) {
	usize room = stream->kept.Length < process->limit ? process->limit - stream->kept.Length : 0;
	usize kept = length < room ? length : room;
	if (kept > 0 && !process->lost &&
		cframeworkListAppendMany(&stream->kept, sizeof(stream->kept), (pointer)data, kept, 1, false, nil, cframeworkAllocationHere) != nil) {
		process->lost = true;
	}
}

static void streamClose(Stream* stream) {
	if (stream->pipe >= 0) {
		close(stream->pipe);
		stream->pipe = -1;
	}
}

// one read; false once the pipe has closed
static bool processRead(ProcessRef process, Stream* stream) {
	char data[readSize];
	ssize_t got;
	do {
		got = read(stream->pipe, data, sizeof(data));
	} while (got < 0 && errno == EINTR);
	if (got <= 0) {
		streamClose(stream);
		return false;
	}
	processKeep(process, stream, data, (usize)got);
	return true;
}

// reads once from each open stream that has something; false when none had
static bool processReadReady(ProcessRef process, int milliseconds) {
	struct pollfd watched[2];
	Stream* streams[2];
	nfds_t count = 0;
	for (int i = 0; i < 2; i++) {
		if (process->streams[i].pipe >= 0) {
			watched[count] = (struct pollfd){process->streams[i].pipe, POLLIN, 0};
			streams[count] = &process->streams[i];
			count++;
		}
	}
	int ready;
	do {
		ready = poll(watched, count, milliseconds);
	} while (ready < 0 && errno == EINTR);
	if (ready <= 0) {
		return false;
	}
	for (nfds_t i = 0; i < count; i++) {
		if (watched[i].revents != 0) {
			processRead(process, streams[i]);
		}
	}
	return true;
}

static bool processReading(ProcessRefMC process) { return process->streams[0].pipe >= 0 || process->streams[1].pipe >= 0; }

// Reads the output until it closes. A program the process started may keep a pipe open after the process has
// ended, so a quiet pipe checks now and then whether the process has ended; if so, what is there is read and the
// rest is not waited for.
static error processReadAll(ProcessRef process, bool forever, Instant deadline) {
	while (processReading(process)) {
		int wait = quietCheck;
		bool timeIsUp = false;
		if (!forever) {
			Duration left = chrono.Until(deadline);
			timeIsUp = left <= 0;
			if (left < quietCheck * chrono.Millisecond) {
				wait = left > 0 ? (int)(left / chrono.Millisecond) : 0;
			}
		}
		if (processReadReady(process, wait)) {
			continue;
		}
		if (processHasEnded(process, false)) {
			while (processReading(process) && processReadReady(process, 0)) {
			}
			streamClose(&process->streams[0]);
			streamClose(&process->streams[1]);
			break;
		}
		if (timeIsUp) {
			return errors.Timeout;
		}
	}
	return nil;
}

static error processAwaitEnd(ProcessRef process, bool forever, Instant deadline) {
	if (forever) {
		processHasEnded(process, true);
		processCollectEnd(process);
		return nil;
	}
	Duration pause = 1 * chrono.Millisecond;
	for (;;) {
		if (processHasEnded(process, false)) {
			processCollectEnd(process);
			return nil;
		}
		Duration left = chrono.Until(deadline);
		if (left <= 0) {
			return errors.Timeout;
		}
		chrono.Sleep(pause < left ? pause : left);
		pause = pause * 2 < longestPause ? pause * 2 : longestPause;
	}
}

// ~~~~ the calls

static void processCleanup(pointer object) {
	ProcessRef process = object;
	exec.Stop(process);
	processHasEnded(process, true);
	processCollectEnd(process);
	streamClose(&process->streams[0]);
	streamClose(&process->streams[1]);
	pthread_mutex_destroy(&process->lock);
}

error cframework_exec_New(AllocatorRef allocator, ProcessRefRef process, ProcessOptions options) {
	Ensure(allocator != nil);
	Ensure(process != nil);
	Ensure(options.Arguments.Length > 0);
	Ensure(options.Output >= exec.OutputInherit && options.Output <= exec.OutputCaptureSeparately);
	*process = nil;

	char program[nativePathSize];
	error err = findProgram(options.Arguments.Data[0], program);
	char folderText[nativePathSize];
	char const* folder = nil;
	if (err == nil && options.Dir.Length > 0) {
		err = nativeText(options.Dir, folderText, sizeof(folderText));
		folder = folderText;
	}
	if (err != nil) {
		return err;
	}
	ProcessRef started = cframeworkAllocate(allocator, 1, sizeof(Process), alignof(Process), cframeworkAllocationHere);
	if (started == nil) {
		return errors.OutOfMemory;
	}
	started->allocator = allocator;
	started->limit = options.OutputLimit != 0 ? options.OutputLimit : defaultOutputLimit;
	for (int i = 0; i < 2; i++) {
		started->streams[i] = (Stream){-1, charListNew(allocator, (ListOptions){})};
	}
	Launch launch;
	err = launchNew(allocator, options, &launch);
	if (err == nil && pthread_mutex_init(&started->lock, nil) != 0) {
		launchDelete(allocator, &launch);
		err = errors.OutOfMemory;
	}
	if (err != nil) {
		charListDelete(&started->streams[0].kept);
		charListDelete(&started->streams[1].kept);
		cframeworkFree(allocator, started, 1, sizeof(Process), alignof(Process), cframeworkAllocationHere);
		return err;
	}

	// a pipe for standard output, and one for standard error when they are captured apart
	int output[2] = {-1, -1};
	int errorPipe[2] = {-1, -1};
	if (capturing(options.Output) && pipeNew(output) != 0) {
		err = processError(errno);
	}
	if (err == nil && options.Output == exec.OutputCaptureSeparately && pipeNew(errorPipe) != 0) {
		err = processError(errno);
	}
	if (err == nil) {
		int const writing[2] = {output[1], errorPipe[1] >= 0 ? errorPipe[1] : output[1]};
		bool spawns = processSpawns && (folder == nil || processSpawnSetsFolder);
		err = (spawns ? spawnStart : forkStart)(program, launch.arguments, launch.environment, folder, options.Output, writing, &started->id);
	}
	for (int i = 0; i < 2; i++) {
		int end = i == 0 ? output[1] : errorPipe[1];
		if (end >= 0) {
			close(end);	 // the child has its own copy; the pipe closes when the child and its children are done
		}
	}
	launchDelete(allocator, &launch);
	if (err == nil && memory.AddCleanup(allocator, processCleanup, started, &started->cleanup) != nil) {
		exec.Stop(started);  // started, but nothing could keep track of it: it must not outlive this call
		processHasEnded(started, true);
		processCollectEnd(started);
		err = errors.OutOfMemory;
	}
	if (err != nil) {
		if (output[0] >= 0) {
			close(output[0]);
		}
		if (errorPipe[0] >= 0) {
			close(errorPipe[0]);
		}
		pthread_mutex_destroy(&started->lock);
		charListDelete(&started->streams[0].kept);
		charListDelete(&started->streams[1].kept);
		cframeworkFree(allocator, started, 1, sizeof(Process), alignof(Process), cframeworkAllocationHere);
		return err;
	}
	started->streams[0].pipe = output[0];
	started->streams[1].pipe = errorPipe[0];
	*process = started;
	return nil;
}

static error processWait(ProcessRef process, bool forever, Duration timeout, ProcessResultRef result) {
	Ensure(process != nil);
	Ensure(result != nil);
	*result = (ProcessResult){};
	Instant deadline = {};
	if (!forever) {
		deadline = chrono.Add(chrono.Now(), timeout);
	}
	error err = processReadAll(process, forever, deadline);
	if (err == nil && !process->ended) {
		err = processAwaitEnd(process, forever, deadline);
	}
	if (err != nil) {
		return err;
	}
	result->ExitCode = process->exitCode;
	result->Signal = process->signal;
	if (process->given) {
		return nil;
	}
	process->given = true;
	stringRef outputs[2] = {&result->Output, &result->ErrorOutput};
	for (int i = 0; i < 2; i++) {
		charList kept = process->streams[i].kept;
		if (kept.Length > 0) {
			charArray copy = charArrayNew(process->allocator, kept.Length);
			if (copy.Length != kept.Length) {
				process->lost = true;
			} else {
				charArrayCopy(copy, charListView(&kept));
				*outputs[i] = (string){copy.Data, copy.Length};
			}
		}
		charListDelete(&process->streams[i].kept);
	}
	return process->lost ? errors.OutOfMemory : nil;
}

error cframework_exec_Wait(ProcessRef process, ProcessResultRef result) { return processWait(process, true, 0, result); }

error cframework_exec_WaitTimeout(ProcessRef process, Duration timeout, ProcessResultRef result) {
	return processWait(process, false, timeout, result);
}

void cframework_exec_Stop(ProcessRef process) {
	Ensure(process != nil);
	pthread_mutex_lock(&process->lock);
	if (!process->ended) {
		kill(process->id, SIGKILL);
	}
	pthread_mutex_unlock(&process->lock);
}

void cframework_exec_Delete(ProcessRefRef process) {
	Ensure(process != nil);
	ProcessRef deleting = *process;
	if (deleting == nil) {
		return;
	}
	processCleanup(deleting);
	charListDelete(&deleting->streams[0].kept);
	charListDelete(&deleting->streams[1].kept);
	memory.RemoveCleanup(deleting->allocator, deleting->cleanup);
	cframeworkFree(deleting->allocator, deleting, 1, sizeof(Process), alignof(Process), cframeworkAllocationHere);
	*process = nil;
}

error cframework_exec_Run(AllocatorRef allocator, ProcessOptions options, ProcessResultRef result) {
	Ensure(result != nil);
	*result = (ProcessResult){};
	ProcessRef process;
	error err = exec.New(allocator, &process, options);
	if (err != nil) {
		return err;
	}
	err = exec.Wait(process, result);
	exec.Delete(&process);
	return err;
}

#endif
