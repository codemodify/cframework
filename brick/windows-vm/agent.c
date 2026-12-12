//
// brick's agent inside its Windows test VM. It starts at every logon, looks for brick's exchange disk (the drive
// with brick-jobs.txt at its root), runs each job written there, writes what the job printed and how it ended back
// to the disk, and shuts the VM down. Plain Win32, on purpose: it must work while cframework's own Windows code is
// what is being tested.
//
// brick-jobs.txt, one job per line:  <id> <seconds allowed> <command line>
// where the command line is quoted as CreateProcess wants it, and `@` stands for the exchange disk's root.
// Results:  results\<id>.out, results\<id>.err, results\<id>.exit (the exit code, or "timeout").
//

#define WIN32_LEAN_AND_MEAN
#define UNICODE

#include <windows.h>

#include <stdbool.h>
#include <string.h>

static wchar_t root[] = L"D:";

static bool findExchange(void) {
	for (wchar_t letter = L'D'; letter <= L'Z'; letter++) {
		wchar_t path[] = L"D:\\brick-jobs.txt";
		path[0] = letter;
		if (GetFileAttributesW(path) != INVALID_FILE_ATTRIBUTES) {
			root[0] = letter;
			return true;
		}
	}
	return false;
}

// "<root>\results\<id><suffix>"
static void resultPath(wchar_t* path, size_t room, char const* id, wchar_t const* suffix) {
	size_t at = 0;
	path[at++] = root[0];
	path[at++] = L':';
	wchar_t const folder[] = L"\\results\\";
	for (size_t i = 0; folder[i] != 0 && at + 1 < room; i++) {
		path[at++] = folder[i];
	}
	for (size_t i = 0; id[i] != 0 && at + 1 < room; i++) {
		path[at++] = (wchar_t)id[i];
	}
	for (size_t i = 0; suffix[i] != 0 && at + 1 < room; i++) {
		path[at++] = suffix[i];
	}
	path[at] = 0;
}

static HANDLE inheritable(wchar_t const* path, DWORD access, DWORD disposition) {
	SECURITY_ATTRIBUTES attributes = {sizeof(attributes), NULL, TRUE};
	return CreateFileW(path, access, FILE_SHARE_READ | FILE_SHARE_WRITE, &attributes, disposition, FILE_ATTRIBUTE_NORMAL, NULL);
}

static void writeText(wchar_t const* path, char const* text) {
	HANDLE file = CreateFileW(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
	if (file != INVALID_HANDLE_VALUE) {
		DWORD written;
		WriteFile(file, text, (DWORD)strlen(text), &written, NULL);
		FlushFileBuffers(file);
		CloseHandle(file);
	}
}

static void runJob(char const* id, unsigned seconds, char const* command) {
	// `@` becomes the exchange disk's root
	char expanded[32768];
	size_t at = 0;
	for (size_t i = 0; command[i] != 0 && at + 3 < sizeof(expanded); i++) {
		if (command[i] == '@') {
			expanded[at++] = (char)root[0];
			expanded[at++] = ':';
		} else {
			expanded[at++] = command[i];
		}
	}
	expanded[at] = 0;
	wchar_t wide[32768];
	if (MultiByteToWideChar(CP_UTF8, 0, expanded, -1, wide, 32768) <= 0) {
		return;
	}
	wchar_t outPath[MAX_PATH];
	wchar_t errPath[MAX_PATH];
	wchar_t exitPath[MAX_PATH];
	resultPath(outPath, MAX_PATH, id, L".out");
	resultPath(errPath, MAX_PATH, id, L".err");
	resultPath(exitPath, MAX_PATH, id, L".exit");
	HANDLE input = inheritable(L"NUL", GENERIC_READ, OPEN_EXISTING);
	HANDLE output = inheritable(outPath, GENERIC_WRITE, CREATE_ALWAYS);
	HANDLE errors = inheritable(errPath, GENERIC_WRITE, CREATE_ALWAYS);
	STARTUPINFOW startup;
	memset(&startup, 0, sizeof(startup));
	startup.cb = sizeof(startup);
	startup.dwFlags = STARTF_USESTDHANDLES;
	startup.hStdInput = input;
	startup.hStdOutput = output;
	startup.hStdError = errors;
	PROCESS_INFORMATION information;
	wchar_t folder[] = L"D:\\";
	folder[0] = root[0];
	char ended[64] = "error";
	if (CreateProcessW(NULL, wide, NULL, NULL, TRUE, CREATE_NO_WINDOW, NULL, folder, &startup, &information)) {
		DWORD waited = WaitForSingleObject(information.hProcess, seconds * 1000u);
		if (waited == WAIT_TIMEOUT) {
			TerminateProcess(information.hProcess, 1);
			WaitForSingleObject(information.hProcess, INFINITE);
			strcpy(ended, "timeout");
		} else {
			DWORD code = 0;
			GetExitCodeProcess(information.hProcess, &code);
			// as a signed number: a crash is a negative NTSTATUS such as -1073741819
			int value = (int)code;
			char digits[16];
			int length = 0;
			unsigned magnitude = value < 0 ? (unsigned)(-(value + 1)) + 1u : (unsigned)value;
			do {
				digits[length++] = (char)('0' + magnitude % 10);
				magnitude /= 10;
			} while (magnitude > 0);
			int out = 0;
			if (value < 0) {
				ended[out++] = '-';
			}
			while (length > 0) {
				ended[out++] = digits[--length];
			}
			ended[out] = 0;
		}
		CloseHandle(information.hThread);
		CloseHandle(information.hProcess);
	}
	CloseHandle(input);
	CloseHandle(output);
	CloseHandle(errors);
	writeText(exitPath, ended);
}

int main(void) {
	if (!findExchange()) {
		return 0;  // a logon without jobs: setup, or someone looking around
	}
	wchar_t jobsPath[] = L"D:\\brick-jobs.txt";
	jobsPath[0] = root[0];
	wchar_t results[] = L"D:\\results";
	results[0] = root[0];
	CreateDirectoryW(results, NULL);
	HANDLE file = CreateFileW(jobsPath, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
	static char jobs[1 << 20];
	DWORD size = 0;
	if (file != INVALID_HANDLE_VALUE) {
		ReadFile(file, jobs, sizeof(jobs) - 1, &size, NULL);
		CloseHandle(file);
	}
	jobs[size] = 0;
	for (char* line = jobs; *line != 0;) {
		char* end = strchr(line, '\n');
		if (end != NULL) {
			*end = 0;
		}
		size_t length = strlen(line);
		if (length > 0 && line[length - 1] == '\r') {
			line[length - 1] = 0;
		}
		char* id = line;
		char* space = strchr(id, ' ');
		if (space != NULL) {
			*space = 0;
			char* limit = space + 1;
			char* command = strchr(limit, ' ');
			if (command != NULL) {
				*command++ = 0;
				unsigned seconds = 0;
				for (char* c = limit; *c >= '0' && *c <= '9'; c++) {
					seconds = seconds * 10 + (unsigned)(*c - '0');
				}
				runJob(id, seconds > 0 ? seconds : 60, command);
			}
		}
		if (end == NULL) {
			break;
		}
		line = end + 1;
	}
	wchar_t done[] = L"D:\\results\\done";
	done[0] = root[0];
	writeText(done, "done");
	wchar_t shutdown[] = L"shutdown.exe /s /t 0 /f";
	STARTUPINFOW startup;
	memset(&startup, 0, sizeof(startup));
	startup.cb = sizeof(startup);
	PROCESS_INFORMATION information;
	if (CreateProcessW(NULL, shutdown, NULL, NULL, FALSE, CREATE_NO_WINDOW, NULL, NULL, &startup, &information)) {
		CloseHandle(information.hThread);
		CloseHandle(information.hProcess);
	}
	return 0;
}
