#include "destination.h"

#include <cframework/concurrency/atomic>
#include <cframework/strconv>

#if defined(cframework_os_unix)

#include <stdlib.h>	 // getenv
#include <sys/stat.h>
#include <syslog.h>

// systemd sets JOURNAL_STREAM to "<device>:<inode>" of the journal's socket for the program's standard output and
// error; children inherit the variable, so it counts only while standard error is that very socket
bool cframeworkLogToJournal(void) {
	char const* stream = getenv("JOURNAL_STREAM");
	if (stream == nil) {
		return false;
	}
	string device;
	string inode;
	uint64 deviceNumber = 0;
	uint64 inodeNumber = 0;
	struct stat seen;
	return strings.Cut((string){stream, strlen(stream)}, ':', &device, &inode) && strconv.ParseUint(device, &deviceNumber) == nil &&
		   strconv.ParseUint(inode, &inodeNumber) == nil && fstat(2, &seen) == 0 && (uint64)seen.st_dev == deviceNumber &&
		   (uint64)seen.st_ino == inodeNumber;
}

static AtomicBool syslogOpen;

error cframeworkLogSyslogOpen(char const* name) {
	if (atomic.SwapBool(&syslogOpen, true)) {
		Panic("one syslog log per process: syslog has one name and one connection");
	}
	openlog(name[0] != 0 ? name : nil, LOG_PID | LOG_NDELAY, LOG_DAEMON);
	return nil;
}

void cframeworkLogSyslog(LogLevel level, string text) {
	static int const priorities[] = {0, LOG_ERR, LOG_WARNING, LOG_INFO, LOG_DEBUG};
	syslog(priorities[level], "%.*s", (int)text.Length, text.Data);
}

void cframeworkLogSyslogClose(void) {
	closelog();
	atomic.StoreBool(&syslogOpen, false);
}

#endif
