#ifndef cframework_logs_h
#define cframework_logs_h

//
// cframework/logs: lines of text with a level, to standard error, a file, syslog or a server.
// design.md section 12 ("Logging"); under-the-hood.md section 18.
//
//		LogRef log;
//		error err = logs.New(allocator, (LogOptions){.Name = NewStringOf("gatewayd")}, &log);
//		logs.Write(log, logs.Info, Formatted("connected to {} in {}", FormatAddress(relay), FormatDuration(took)));
//		// 2026-10-25T13:45:07.123456789Z info gatewayd: connected to 192.0.2.1:5959 in 1.2s
//		logs.Delete(&log);
//
// Writing never fails out loud: a line that cannot be written is lost, since there is nowhere left to say so. Each
// line is one write, from any thread, built on the stack: logging works when memory has run out. A line longer
// than 2 KB is cut, and ends with " [cut]".
//

#include <cframework/memory>
#include <cframework/network/net>
#include <cframework/strings>
#include <cframework/types>

typedef enum : uint8 {
	cframework_logs_Error = 1,
	cframework_logs_Warning,
	cframework_logs_Info,
	cframework_logs_Debug,
} LogLevel;

typedef enum : uint8 {
	cframework_logs_ToStderr, // the zero value; under systemd, the journal's form
	cframework_logs_ToFile,          // appended to; created when missing
	cframework_logs_ToSyslog,        // unix only: errors.NotSupported elsewhere; one such log per process
	cframework_logs_ToServer,        // one UDP datagram per line
} LogDestination;

typedef struct {
	string Name;		  // in each line, and syslog's name for the program; optional
	LogLevel Level;		  // lines below it are dropped; 0: logs.Info
	LogDestination To;	  // the zero value: standard error
	string Path;		  // logs.ToFile
	Address Server;		  // logs.ToServer
} LogOptions;  // the zero value means standard error, at logs.Info

typedef struct Log Log;	 // contents private to the implementation
DefineRef(Log);

// on success `log` is set; a file that cannot be opened gives its error (errors.NotFound for a missing folder,
// errors.PermissionDenied, ...)
[[nodiscard]] error cframework_logs_New(AllocatorRef allocator, LogOptions options, LogRefRef log);

// closes what it writes to, frees it, sets the reference to nil; usable with Deferred
void cframework_logs_Delete(LogRefRef log);

// one line, unless `level` is below the log's; from any thread
void cframework_logs_Write(LogRef log, LogLevel level, FormattedText text);

// a file log opens its path again, after logrotate moved the file away (by custom, on SIGHUP); others: nil. On an
// error the log goes on writing to the file it had.
[[nodiscard]] error cframework_logs_Reopen(LogRef log);

// ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~
// The package: cframework_logs_<Name> above is called or read as logs.<Name>. The table is constant, so an
// optimised build calls the functions directly and folds the constants.

typedef struct {
	typeof(cframework_logs_New)* New cframeworkMustUse;
	typeof(cframework_logs_Delete)* Delete;
	typeof(cframework_logs_Write)* Write;
	typeof(cframework_logs_Reopen)* Reopen cframeworkMustUse;
	LogLevel Error;
	LogLevel Warning;
	LogLevel Info;
	LogLevel Debug;
	LogDestination ToStderr;
	LogDestination ToFile;
	LogDestination ToSyslog;
	LogDestination ToServer;
} cframeworkLogsPackage;

[[maybe_unused]] static cframeworkLogsPackage const logs = {
	.New = cframework_logs_New,
	.Delete = cframework_logs_Delete,
	.Write = cframework_logs_Write,
	.Reopen = cframework_logs_Reopen,
	.Error = cframework_logs_Error,
	.Warning = cframework_logs_Warning,
	.Info = cframework_logs_Info,
	.Debug = cframework_logs_Debug,
	.ToStderr = cframework_logs_ToStderr,
	.ToFile = cframework_logs_ToFile,
	.ToSyslog = cframework_logs_ToSyslog,
	.ToServer = cframework_logs_ToServer,
};

#endif
