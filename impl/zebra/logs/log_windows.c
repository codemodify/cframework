#include "destination.h"

#if defined(cframework_os_windows)

// Windows has no syslog, and the journal is systemd's
bool cframeworkLogToJournal(void) { return false; }

error cframeworkLogSyslogOpen(char const* name) {
	(void)name;
	return errors.NotSupported;
}

void cframeworkLogSyslog(LogLevel level, string text) { (void)level, (void)text; }

void cframeworkLogSyslogClose(void) {}

#endif
