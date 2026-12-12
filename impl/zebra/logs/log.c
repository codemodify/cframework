#include "destination.h"

#include <cframework/chrono>
#include <cframework/concurrency/locks>
#include <cframework/os>

struct Log {
	AllocatorRef allocator;
	LogLevel level;
	LogDestination to;
	bool journal;	   // standard error is the journal: its level prefix, no time or name
	charArray name;	   // terminated, for syslog
	charArray path;	   // terminated, for Reopen
	MutexRef mutex;	   // the file may change under a Reopen
	FileRef file;
	SocketRef socket;
};

enum {
	lineSize = 2048,
	lineRoom = lineSize - 8,  // the cut mark always fits after the text
};

static string const levelWords[] = {
	cframeworkStringInitializer(""),		 cframeworkStringInitializer("error"), cframeworkStringInitializer("warning"),
	cframeworkStringInitializer("info"), cframeworkStringInitializer("debug"),
};
static uint8 const journalLevels[] = {0, 3, 4, 6, 7};  // syslog's numbers, which the journal reads from "<n>"

static void logFree(LogRef log) {
	if (log->file != nil) {
		os.Close(&log->file);
	}
	if (log->socket != nil) {
		net.DeleteSocket(&log->socket);
	}
	if (log->mutex != nil) {
		locks.DeleteMutex(&log->mutex);
	}
	strings.DeleteCString(log->allocator, &log->name);
	strings.DeleteCString(log->allocator, &log->path);
	AllocatorRef allocator = log->allocator;
	DeleteValue(allocator, &log);
}

error cframework_logs_New(AllocatorRef allocator, LogOptions options, LogRefRef result) {
	Ensure(allocator != nil && result != nil);
	Ensure(options.Level <= logs.Debug && options.To <= logs.ToServer);
	*result = nil;
	LogRef log = NewValue(allocator, Log);
	if (log == nil) {
		return errors.OutOfMemory;
	}
	log->allocator = allocator;
	log->level = options.Level != 0 ? options.Level : logs.Info;
	log->to = options.To;
	log->name = strings.NewCString(allocator, options.Name);
	error err = log->name.Data != nil ? nil : errors.OutOfMemory;
	if (err == nil && options.To == logs.ToStderr) {
		log->journal = cframeworkLogToJournal();
	} else if (err == nil && options.To == logs.ToFile) {
		Ensure(options.Path.Length > 0);
		log->path = strings.NewCString(allocator, options.Path);
		log->mutex = locks.NewMutex(allocator);
		err = log->path.Data != nil && log->mutex != nil ? nil : errors.OutOfMemory;
		err = err != nil ? err : os.Open(allocator, &log->file, options.Path, os.ForAppending, (FileOptions){});
	} else if (err == nil && options.To == logs.ToSyslog) {
		err = cframeworkLogSyslogOpen(log->name.Data);
	} else if (err == nil && options.To == logs.ToServer) {
		Ensure(options.Server.Family != net.NoAddress);
		err = net.NewSocket(allocator, &log->socket, net.Udp, options.Server.Family);
		err = err != nil ? err : net.Connect(log->socket, options.Server);
	}
	if (err != nil) {
		logFree(log);
		return err;
	}
	*result = log;
	return nil;
}

void cframework_logs_Delete(LogRefRef reference) {
	Ensure(reference != nil);
	LogRef log = *reference;
	if (log == nil) {
		return;
	}
	if (log->to == logs.ToSyslog) {
		cframeworkLogSyslogClose();
	}
	logFree(log);
	*reference = nil;
}

void cframework_logs_Write(LogRef log, LogLevel level, FormattedText text) {
	Ensure(log != nil);
	Ensure(level >= logs.Error && level <= logs.Debug);
	if (level > log->level) {
		return;
	}
	char storage[lineSize];
	StringBuilder line = strings.NewBuilderOf((byteArray){(byte*)storage, lineRoom}, nil, (StringBuilderOptions){});
	bool timed = log->to != logs.ToSyslog && !log->journal;	 // syslog and the journal record the time and name
	if (log->journal) {
		strings.AppendFormat(&line, "<{}>", FormatUint(journalLevels[level]));
	} else if (timed) {
		strings.AppendFormat(&line, "{} {} ", FormatTime(chrono.WallNow()), FormatString(levelWords[level]));
		if (log->name.Length > 0) {
			strings.AppendFormat(&line, "{}: ", FormatString((string){log->name.Data, log->name.Length}));
		}
	}
	cframework_strings_AppendFormat(&line, text);	// a Formatted(...) already, so not through the macro
	bool lines = log->to == logs.ToStderr || log->to == logs.ToFile;	 // a datagram or syslog entry is a line already
	if (lines) {
		strings.Append(&line, NewStringOf("\n"));
	}
	string written = strings.Text(&line);
	if (strings.Full(&line)) {
		string mark = lines ? NewStringOf(" [cut]\n") : NewStringOf(" [cut]");
		memcpy(storage + written.Length, mark.Data, mark.Length);
		written = (string){storage, written.Length + mark.Length};
	}
	switch (log->to) {
	case cframework_logs_ToStderr:
		os.WriteStderr(written);
		break;
	case cframework_logs_ToFile:
		locks.Lock(log->mutex);
		(void)!os.WriteString(log->file, written);
		locks.Unlock(log->mutex);
		break;
	case cframework_logs_ToSyslog:
		cframeworkLogSyslog(level, written);
		break;
	case cframework_logs_ToServer:
		(void)!net.SendString(log->socket, written, nil);
		break;
	}
}

error cframework_logs_Reopen(LogRef log) {
	Ensure(log != nil);
	if (log->to != logs.ToFile) {
		return nil;
	}
	FileRef fresh = nil;
	error err = os.Open(log->allocator, &fresh, (string){log->path.Data, log->path.Length}, os.ForAppending, (FileOptions){});
	if (err != nil) {
		return err;
	}
	locks.Lock(log->mutex);
	FileRef old = log->file;
	log->file = fresh;
	locks.Unlock(log->mutex);
	os.Close(&old);
	return nil;
}
