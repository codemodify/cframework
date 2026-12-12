#define WIN32_LEAN_AND_MEAN
#define UNICODE

#include <cframework/chrono>
#include <cframework/exec>
#include <cframework/memory>

#if defined(cframework_os_windows)

#include <windows.h>

#include <wchar.h>

// Programs start with CreateProcessW. Its command line is one string, which the program's C runtime splits again,
// so every argument is quoted by the rules that runtime undoes. A `.bat` or `.cmd` file would run through cmd.exe,
// whose own rules differ and have let crafted arguments run commands (the "BatBadBut" problem), so they are
// refused. Only the child's own three handles are inherited, through the handle-list attribute. The output pipes
// cannot be polled as on unix, so they are checked for waiting bytes (PeekNamedPipe) between short pauses.

enum {
	pathLimit = 4096,
	widePathSize = pathLimit + 8,
	defaultOutputLimit = 4 * 1024 * 1024,
	readSize = 4096,
};

static Duration const longestPause = 10 * chrono.Millisecond;

typedef struct {
	HANDLE pipe;  // the reading end; nil when not captured, or once it is done
	charList kept;
} Stream;

struct Process {
	HANDLE handle;
	Stream streams[2];
	usize limit;
	bool lost;
	bool given;
	bool ended;
	int32 exitCode;
	AllocatorRef allocator;
	pointer cleanup;
};

static error processError(DWORD code) {
	switch (code) {
	case ERROR_FILE_NOT_FOUND:
	case ERROR_PATH_NOT_FOUND:
	case ERROR_DIRECTORY:
	case ERROR_INVALID_NAME:
		return errors.NotFound;
	case ERROR_ACCESS_DENIED:
		return errors.PermissionDenied;
	case ERROR_NOT_ENOUGH_MEMORY:
	case ERROR_OUTOFMEMORY:
		return errors.OutOfMemory;
	case ERROR_BAD_EXE_FORMAT:
		return errors.NotSupported;
	default:
		return errors.System;
	}
}

static bool holdsZero(string text) { return text.Length > 0 && memchr(text.Data, 0, text.Length) != nil; }

// UTF-8 into a wide buffer, terminated; false when it does not fit or is not UTF-8
static bool toWide(string text, wchar_t* wide, usize room) {
	if (text.Length == 0) {
		wide[0] = 0;
		return true;
	}
	int length = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.Data, (int)text.Length, wide, (int)room - 1);
	if (length <= 0) {
		return false;
	}
	wide[length] = 0;
	return true;
}

static bool endsWithInsensitive(wchar_t const* text, wchar_t const* end) {
	usize a = wcslen(text);
	usize b = wcslen(end);
	return a >= b && _wcsicmp(text + a - b, end) == 0;
}

static bool isProgramFile(wchar_t const* path) {
	DWORD attributes = GetFileAttributesW(path);
	return attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_DIRECTORY) == 0;
}

// as cmd.exe finds programs: the name as given when it has a folder, else each PATH folder in turn; without an
// extension, each of PATHEXT's
static error findProgram(string name, wchar_t found[widePathSize]) {
	if (name.Length == 0) {
		return errors.NotFound;
	}
	if (holdsZero(name)) {
		return errors.NotSupported;
	}
	wchar_t wanted[widePathSize];
	if (!toWide(name, wanted, widePathSize)) {
		return errors.NotFound;
	}
	for (wchar_t* c = wanted; *c != 0; c++) {
		if (*c == L'/') {
			*c = L'\\';
		}
	}
	wchar_t extensions[1024];
	if (GetEnvironmentVariableW(L"PATHEXT", extensions, 1024) == 0) {
		wcscpy(extensions, L".COM;.EXE;.BAT;.CMD");
	}
	bool hasExtension = wcsrchr(wanted, L'.') != nil && wcsrchr(wanted, L'.') > wcsrchr(wanted, L'\\');
	bool hasFolder = wcschr(wanted, L'\\') != nil || wcschr(wanted, L':') != nil;

	static wchar_t folders[32768];	// the most an environment variable can hold; under a lock below
	static SRWLOCK lock = SRWLOCK_INIT;
	AcquireSRWLockExclusive(&lock);
	DWORD length = hasFolder ? 0 : GetEnvironmentVariableW(L"PATH", folders, 32768);
	error result = errors.NotFound;
	wchar_t const* folder = folders;
	for (bool first = true; result == errors.NotFound; first = false) {
		wchar_t base[widePathSize];
		usize used = 0;
		if (hasFolder) {
			if (!first) {
				break;
			}
		} else if (first) {
			used = 0;  // the current folder first, as cmd.exe does
		} else {
			if (folder == nil || *folder == 0 || length == 0) {
				break;
			}
			wchar_t const* end = wcschr(folder, L';');
			usize size = end != nil ? (usize)(end - folder) : wcslen(folder);
			if (size + 2 >= widePathSize) {
				folder = end != nil ? end + 1 : nil;
				continue;
			}
			memcpy(base, folder, size * sizeof(wchar_t));
			used = size;
			if (used > 0 && base[used - 1] != L'\\') {
				base[used++] = L'\\';
			}
			folder = end != nil ? end + 1 : nil;
		}
		usize nameLength = wcslen(wanted);
		if (used + nameLength + 16 >= widePathSize) {
			continue;
		}
		memcpy(base + used, wanted, (nameLength + 1) * sizeof(wchar_t));
		if (hasExtension && isProgramFile(base)) {
			wcscpy(found, base);
			result = nil;
			break;
		}
		if (!hasExtension) {
			wchar_t const* extension = extensions;
			while (result == errors.NotFound && *extension != 0) {
				wchar_t const* end = wcschr(extension, L';');
				usize size = end != nil ? (usize)(end - extension) : wcslen(extension);
				if (size < 16) {
					memcpy(base + used + nameLength, extension, size * sizeof(wchar_t));
					base[used + nameLength + size] = 0;
					if (isProgramFile(base)) {
						wcscpy(found, base);
						result = nil;
					}
				}
				extension = end != nil ? end + 1 : extension + size;
			}
		}
	}
	ReleaseSRWLockExclusive(&lock);
	return result;
}

static error toUtf8(AllocatorRef allocator, wchar_t const* wide, stringRef text) {
	int bytes = WideCharToMultiByte(CP_UTF8, 0, wide, -1, nil, 0, nil, nil);
	charArray copy = charArrayNew(allocator, bytes > 1 ? (usize)bytes - 1 : 0);
	if (bytes <= 1 || copy.Length != (usize)bytes - 1) {
		return bytes <= 1 ? errors.NotFound : errors.OutOfMemory;
	}
	char* full = (char*)cframeworkAllocate(allocator, 1, (usize)bytes, 1, cframeworkAllocationHere);
	if (full == nil) {
		charArrayDelete(allocator, &copy);
		return errors.OutOfMemory;
	}
	WideCharToMultiByte(CP_UTF8, 0, wide, -1, full, bytes, nil, nil);
	for (int i = 0; i < bytes - 1; i++) {
		copy.Data[i] = full[i] == '\\' ? '/' : full[i];
	}
	cframeworkFree(allocator, full, 1, (usize)bytes, 1, cframeworkAllocationHere);
	*text = (string){copy.Data, copy.Length};
	return nil;
}

error cframework_exec_LookPath(AllocatorRef allocator, string name, stringRef path) {
	Ensure(allocator != nil);
	Ensure(path != nil);
	*path = (string){nil, 0};
	wchar_t found[widePathSize];
	error err = findProgram(name, found);
	return err != nil ? err : toUtf8(allocator, found, path);
}

// ~~~~ the command line and the environment block, as CreateProcessW wants them

// appends `text` in UTF-16 at `*at`; false when it does not fit
static bool appendWide(wchar_t* into, usize room, usizeRef at, string text) {
	if (text.Length == 0) {
		return true;
	}
	int length = MultiByteToWideChar(CP_UTF8, 0, text.Data, (int)text.Length, into + *at, (int)(room - *at));
	if (length <= 0) {
		return false;
	}
	*at += (usize)length;
	return true;
}

static bool appendUnit(wchar_t* into, usize room, usizeRef at, wchar_t unit) {
	if (*at + 1 >= room) {
		return false;
	}
	into[(*at)++] = unit;
	return true;
}

// The C runtime's rules: an argument with a space, a tab or a quote, or an empty one, is quoted; inside quotes,
// backslashes are literal unless a quote follows them, so backslashes before a quote, and before the closing
// quote, are doubled, and a quote is escaped.
static bool appendArgument(wchar_t* into, usize room, usizeRef at, string argument) {
	bool quoted = argument.Length == 0 || memchr(argument.Data, ' ', argument.Length) || memchr(argument.Data, '\t', argument.Length) ||
				  memchr(argument.Data, '"', argument.Length);
	if (!quoted) {
		return appendWide(into, room, at, argument);
	}
	bool fits = appendUnit(into, room, at, L'"');
	usize backslashes = 0;
	for (usize i = 0; fits && i < argument.Length; i++) {
		char c = argument.Data[i];
		if (c == '\\') {
			backslashes++;
			continue;
		}
		usize copies = c == '"' ? 2 * backslashes + 1 : backslashes;
		for (usize b = 0; fits && b < copies; b++) {
			fits = appendUnit(into, room, at, L'\\');
		}
		backslashes = 0;
		// one byte of UTF-8 at a time would break characters apart: take the whole character
		usize length = 1;
		while (i + length < argument.Length && ((byte)argument.Data[i + length] & 0xC0) == 0x80) {
			length++;
		}
		fits = fits && appendWide(into, room, at, part(argument, i, i + length));
		i += length - 1;
	}
	for (usize b = 0; fits && b < 2 * backslashes; b++) {
		fits = appendUnit(into, room, at, L'\\');
	}
	return fits && appendUnit(into, room, at, L'"');
}

typedef struct {
	wchar_t* commandLine;
	wchar_t* environment;  // nil: this process's own
	pointer memory;
	usize size;
} Launch;

static error launchNew(AllocatorRef allocator, ProcessOptions options, Launch* launch) {
	*launch = (Launch){};
	usize units = 2;
	for (usize i = 0; i < options.Arguments.Length; i++) {
		if (holdsZero(options.Arguments.Data[i])) {
			return errors.NotSupported;
		}
		units += 3 * options.Arguments.Data[i].Length + 3;	// room for every backslash doubled, and the quotes
	}
	wchar_t* inherited = nil;
	usize inheritedUnits = 0;
	if (options.Environment.Length > 0) {
		inherited = GetEnvironmentStringsW();
		while (inherited != nil && (inherited[inheritedUnits] != 0 || inherited[inheritedUnits + 1] != 0)) {
			inheritedUnits++;
		}
		units += inheritedUnits + 2;
		for (usize i = 0; i < options.Environment.Length; i++) {
			string entry = options.Environment.Data[i];
			Ensure(entry.Length > 0 && memchr(entry.Data, '=', entry.Length) != nil);
			if (holdsZero(entry)) {
				FreeEnvironmentStringsW(inherited);
				return errors.NotSupported;
			}
			units += entry.Length + 1;
		}
	}
	launch->size = units * sizeof(wchar_t);
	launch->memory = cframeworkAllocate(allocator, 1, launch->size, alignof(wchar_t), cframeworkAllocationHere);
	if (launch->memory == nil) {
		if (inherited != nil) {
			FreeEnvironmentStringsW(inherited);
		}
		return errors.OutOfMemory;
	}
	wchar_t* text = launch->memory;
	usize at = 0;
	bool fits = true;
	for (usize i = 0; fits && i < options.Arguments.Length; i++) {
		fits = (i == 0 || appendUnit(text, units, &at, L' ')) && appendArgument(text, units, &at, options.Arguments.Data[i]);
	}
	fits = fits && appendUnit(text, units, &at, 0);
	launch->commandLine = text;
	if (fits && options.Environment.Length > 0) {
		launch->environment = text + at;
		// the inherited entries the options do not replace, then the options'
		for (usize from = 0; fits && inherited != nil && inherited[from] != 0;) {
			usize length = wcslen(inherited + from);
			bool replaced = false;
			for (usize i = 0; i < options.Environment.Length && !replaced; i++) {
				string entry = options.Environment.Data[i];
				usize name = (usize)((char const*)memchr(entry.Data, '=', entry.Length) - entry.Data);
				wchar_t wide[512];
				replaced = name < 511 && MultiByteToWideChar(CP_UTF8, 0, entry.Data, (int)name, wide, 511) == (int)name &&
						   _wcsnicmp(inherited + from, wide, name) == 0 && inherited[from + name] == L'=';
			}
			if (!replaced) {
				memcpy(text + at, inherited + from, (length + 1) * sizeof(wchar_t));
				at += length + 1;
			}
			from += length + 1;
		}
		for (usize i = 0; fits && i < options.Environment.Length; i++) {
			fits = appendWide(text, units, &at, options.Environment.Data[i]) && appendUnit(text, units, &at, 0);
		}
		fits = fits && appendUnit(text, units, &at, 0);
	}
	if (inherited != nil) {
		FreeEnvironmentStringsW(inherited);
	}
	if (!fits) {
		cframeworkFree(allocator, launch->memory, 1, launch->size, alignof(wchar_t), cframeworkAllocationHere);
		return errors.OutOfMemory;
	}
	return nil;
}

static void launchDelete(AllocatorRef allocator, Launch* launch) {
	cframeworkFree(allocator, launch->memory, 1, launch->size, alignof(wchar_t), cframeworkAllocationHere);
}

// ~~~~ starting

static HANDLE nullDevice(DWORD access) {
	SECURITY_ATTRIBUTES inherited = {sizeof(inherited), nil, TRUE};
	return CreateFileW(L"NUL", access, FILE_SHARE_READ | FILE_SHARE_WRITE, &inherited, OPEN_EXISTING, 0, nil);
}

// a pipe whose writing end the child inherits and whose reading end stays here
static bool pipeNew(HANDLE* reading, HANDLE* writing) {
	SECURITY_ATTRIBUTES inherited = {sizeof(inherited), nil, TRUE};
	if (!CreatePipe(reading, writing, &inherited, 0)) {
		return false;
	}
	SetHandleInformation(*reading, HANDLE_FLAG_INHERIT, 0);
	return true;
}

static void closeIfOpen(HANDLE* handle) {
	if (*handle != nil && *handle != INVALID_HANDLE_VALUE) {
		CloseHandle(*handle);
	}
	*handle = nil;
}

static void processCleanup(pointer object);

error cframework_exec_New(AllocatorRef allocator, ProcessRefRef process, ProcessOptions options) {
	Ensure(allocator != nil);
	Ensure(process != nil);
	Ensure(options.Arguments.Length > 0);
	Ensure(options.Output >= exec.OutputInherit && options.Output <= exec.OutputCaptureSeparately);
	*process = nil;
	wchar_t program[widePathSize];
	error err = findProgram(options.Arguments.Data[0], program);
	if (err == nil && (endsWithInsensitive(program, L".bat") || endsWithInsensitive(program, L".cmd"))) {
		err = errors.NotSupported;	// cmd.exe's own quoting rules: see above
	}
	wchar_t folder[widePathSize];
	if (err == nil && options.Dir.Length > 0 && (holdsZero(options.Dir) || !toWide(options.Dir, folder, widePathSize))) {
		err = holdsZero(options.Dir) ? errors.NotSupported : errors.NotFound;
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
		started->streams[i] = (Stream){nil, charListNew(allocator, (ListOptions){})};
	}
	Launch launch;
	err = launchNew(allocator, options, &launch);

	HANDLE input = nil;
	HANDLE output = nil;
	HANDLE errorPipe = nil;
	HANDLE readOutput = nil;
	HANDLE readErrors = nil;
	if (err == nil) {
		input = nullDevice(GENERIC_READ);
		bool made = input != INVALID_HANDLE_VALUE;
		switch (options.Output) {
		case cframework_exec_OutputInherit:
			output = GetStdHandle(STD_OUTPUT_HANDLE);
			errorPipe = GetStdHandle(STD_ERROR_HANDLE);
			break;
		case cframework_exec_OutputDiscard:
			output = nullDevice(GENERIC_WRITE);
			errorPipe = output;
			made = made && output != INVALID_HANDLE_VALUE;
			break;
		case cframework_exec_OutputCapture:
			made = made && pipeNew(&readOutput, &output);
			errorPipe = output;
			break;
		case cframework_exec_OutputCaptureSeparately:
			made = made && pipeNew(&readOutput, &output) && pipeNew(&readErrors, &errorPipe);
			break;
		}
		if (!made) {
			err = processError(GetLastError());
		}
	}

	if (err == nil) {
		// only these handles reach the child, whatever else this process has open and inheritable
		HANDLE handles[3] = {input, output, errorPipe};
		usize count = errorPipe == output ? 2 : 3;
		SIZE_T size = 0;
		InitializeProcThreadAttributeList(nil, 1, 0, &size);
		LPPROC_THREAD_ATTRIBUTE_LIST attributes = cframeworkAllocate(allocator, 1, size, alignof(pointer), cframeworkAllocationHere);
		BOOL ready = attributes != nil && InitializeProcThreadAttributeList(attributes, 1, 0, &size);
		ready = ready && UpdateProcThreadAttribute(attributes, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, handles, count * sizeof(HANDLE), nil, nil);
		STARTUPINFOEXW startup;
		memset(&startup, 0, sizeof(startup));
		startup.StartupInfo.cb = sizeof(startup);
		startup.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
		startup.StartupInfo.hStdInput = input;
		startup.StartupInfo.hStdOutput = output;
		startup.StartupInfo.hStdError = errorPipe;
		startup.lpAttributeList = ready ? attributes : nil;
		PROCESS_INFORMATION information;
		DWORD flags = CREATE_UNICODE_ENVIRONMENT | (ready ? EXTENDED_STARTUPINFO_PRESENT : 0);
		if (!CreateProcessW(program, launch.commandLine, nil, nil, TRUE, flags, launch.environment, options.Dir.Length > 0 ? folder : nil,
							&startup.StartupInfo, &information)) {
			err = processError(GetLastError());
		} else {
			CloseHandle(information.hThread);
			started->handle = information.hProcess;
		}
		if (ready) {
			DeleteProcThreadAttributeList(attributes);
		}
		if (attributes != nil) {
			cframeworkFree(allocator, attributes, 1, size, alignof(pointer), cframeworkAllocationHere);
		}
	}
	if (launch.memory != nil) {
		launchDelete(allocator, &launch);
	}
	// the child has its own copies now
	closeIfOpen(&input);
	if (options.Output != exec.OutputInherit) {
		if (errorPipe != output) {
			closeIfOpen(&errorPipe);
		}
		closeIfOpen(&output);
	}
	started->streams[0].pipe = readOutput;
	started->streams[1].pipe = readErrors;
	if (err == nil && memory.AddCleanup(allocator, processCleanup, started, &started->cleanup) != nil) {
		err = errors.OutOfMemory;
		processCleanup(started);
	} else if (err != nil) {
		closeIfOpen(&started->streams[0].pipe);
		closeIfOpen(&started->streams[1].pipe);
	}
	if (err != nil) {
		charListDelete(&started->streams[0].kept);
		charListDelete(&started->streams[1].kept);
		cframeworkFree(allocator, started, 1, sizeof(Process), alignof(Process), cframeworkAllocationHere);
		return err;
	}
	*process = started;
	return nil;
}

// ~~~~ waiting

static void processKeep(ProcessRef process, Stream* stream, char const* data, usize length) {
	usize room = stream->kept.Length < process->limit ? process->limit - stream->kept.Length : 0;
	usize kept = length < room ? length : room;
	if (kept > 0 && !process->lost &&
		cframeworkListAppendMany(&stream->kept, sizeof(stream->kept), (pointer)data, kept, 1, false, nil, cframeworkAllocationHere) != nil) {
		process->lost = true;
	}
}

// reads what is waiting in each pipe without blocking; true when something was read
static bool processReadWaiting(ProcessRef process) {
	bool read = false;
	for (int i = 0; i < 2; i++) {
		Stream* stream = &process->streams[i];
		while (stream->pipe != nil) {
			DWORD waiting = 0;
			if (!PeekNamedPipe(stream->pipe, nil, 0, nil, &waiting, nil)) {
				closeIfOpen(&stream->pipe);	 // broken: every writer has closed it
				break;
			}
			if (waiting == 0) {
				break;
			}
			char data[readSize];
			DWORD got = 0;
			if (!ReadFile(stream->pipe, data, waiting < sizeof(data) ? waiting : sizeof(data), &got, nil) || got == 0) {
				closeIfOpen(&stream->pipe);
				break;
			}
			processKeep(process, stream, data, got);
			read = true;
		}
	}
	return read;
}

static bool processHasEnded(ProcessRef process) { return WaitForSingleObject(process->handle, 0) == WAIT_OBJECT_0; }

static void processCollectEnd(ProcessRef process) {
	if (!process->ended) {
		DWORD code = 0;
		GetExitCodeProcess(process->handle, &code);
		process->exitCode = (int32)code;
		process->ended = true;
	}
}

// Reads until both pipes have closed, or until the process has ended and nothing more is waiting: a program it
// started may keep a pipe open after it has gone.
static error processWaitUntil(ProcessRef process, bool forever, Instant deadline) {
	Duration pause = 1 * chrono.Millisecond;
	for (;;) {
		bool reading = process->streams[0].pipe != nil || process->streams[1].pipe != nil;
		if (!reading) {
			DWORD wait = INFINITE;
			if (!forever) {
				Duration left = chrono.Until(deadline);
				wait = left <= 0 ? 0 : (DWORD)((left + chrono.Millisecond - 1) / chrono.Millisecond);
			}
			if (WaitForSingleObject(process->handle, wait) != WAIT_OBJECT_0) {
				return errors.Timeout;
			}
			processCollectEnd(process);
			return nil;
		}
		if (processReadWaiting(process)) {
			pause = 1 * chrono.Millisecond;
			continue;
		}
		if (processHasEnded(process)) {
			processReadWaiting(process);
			closeIfOpen(&process->streams[0].pipe);
			closeIfOpen(&process->streams[1].pipe);
			continue;
		}
		if (!forever && chrono.Until(deadline) <= 0) {
			return errors.Timeout;
		}
		chrono.Sleep(pause);
		pause = pause * 2 < longestPause ? pause * 2 : longestPause;
	}
}

static error processWait(ProcessRef process, bool forever, Duration timeout, ProcessResultRef result) {
	Ensure(process != nil);
	Ensure(result != nil);
	*result = (ProcessResult){};
	Instant deadline = {};
	if (!forever) {
		deadline = chrono.Add(chrono.Now(), timeout);
	}
	error err = processWaitUntil(process, forever, deadline);
	if (err != nil) {
		return err;
	}
	result->ExitCode = process->exitCode;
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

// the handle stays open until the process is deleted, so it can never name another program: any thread may stop it
void cframework_exec_Stop(ProcessRef process) {
	Ensure(process != nil);
	TerminateProcess(process->handle, 1);
}

static void processCleanup(pointer object) {
	ProcessRef process = object;
	TerminateProcess(process->handle, 1);
	WaitForSingleObject(process->handle, INFINITE);
	processCollectEnd(process);
	closeIfOpen(&process->streams[0].pipe);
	closeIfOpen(&process->streams[1].pipe);
	closeIfOpen(&process->handle);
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
