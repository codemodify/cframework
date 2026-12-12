#ifndef cframework_impl_zebra_log_destination_h
#define cframework_impl_zebra_log_destination_h

// What the log's files share. log.c has the portable part: building a line and writing it to standard error, a
// file or a server. Each platform's file (log_unix.c, log_windows.c) has syslog and the systemd journal.

#include <cframework/logs>

bool cframeworkLogToJournal(void);	 // standard error is systemd's journal

// the process's one syslog connection, under `name` (terminated, kept until closed); errors.NotSupported on Windows
[[nodiscard]] error cframeworkLogSyslogOpen(char const* name);
void cframeworkLogSyslog(LogLevel level, string text);
void cframeworkLogSyslogClose(void);

#endif
