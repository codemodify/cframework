#include <cframework/testing>

#include <cframework/concurrency/threads>
#include <cframework/logs>
#include <cframework/memory>
#include <cframework/network/net>
#include <cframework/os>

#include <stdio.h>

// "<the test folder>/<name>"
typedef struct {
	char text[1024];
} TestPath;

static string Place(TestPath* path, char const* name) {
	string folder = testing.TempDir();
	snprintf(path->text, sizeof(path->text), "%.*s/%s", (int)folder.Length, folder.Data, name);
	return (string){path->text, strlen(path->text)};
}

// the file's lines, without the times: "info tool: hello" for each line; empty when it cannot be read
typedef struct {
	byteArray contents;
	usize count;
	string lines[64];
} Lines;

static Lines Read(string path) {
	Lines read = {};
	if (os.ReadFile(memory.System(), path, &read.contents) != nil) {
		return read;
	}
	string rest = StringOfBytes(read.contents);
	string line;
	while (read.count < 64 && strings.Cut(rest, '\n', &line, &rest)) {
		string time;
		string after;
		read.lines[read.count++] = strings.Cut(line, ' ', &time, &after) ? after : line;
	}
	return read;
}

static void Forget(Lines* read) { byteArrayDelete(memory.System(), &read->contents); }

Test(cframework/logs, AFileGetsTheLinesAtOrAboveItsLevel) {
	TestPath place;
	string path = Place(&place, "levels.log");
	LogRef log;
	LogOptions options = {.Name = NewStringOf("tool"), .Level = logs.Info, .To = logs.ToFile, .Path = path};
	Check(logs.New(memory.System(), options, &log) == nil);
	logs.Write(log, logs.Error, Formatted("disk {} is full", FormatString(NewStringOf("/data"))));
	logs.Write(log, logs.Warning, Formatted("retrying in {}", FormatDuration(5 * chrono.Second)));
	logs.Write(log, logs.Info, Formatted("connected"));
	logs.Write(log, logs.Debug, Formatted("not written: below the level"));
	logs.Delete(&log);
	Check(log == nil);

	Lines read = Read(path);
	Check(read.count == 3);
	Check(strings.Equal(read.lines[0], NewStringOf("error tool: disk /data is full")));
	Check(strings.Equal(read.lines[1], NewStringOf("warning tool: retrying in 5s")));
	Check(strings.Equal(read.lines[2], NewStringOf("info tool: connected")));
	string first = StringOfBytes(read.contents);
	Check(first.Length > 30 && first.Data[4] == '-' && first.Data[10] == 'T');	// it starts with the time, RFC 3339
	Forget(&read);
	Check(os.Remove(path) == nil);
}

Test(cframework/logs, AFileIsAppendedToAndReopenedAfterRotation) {
	TestPath place;
	TestPath rotatedPlace;
	string path = Place(&place, "rotated.log");
	string rotated = Place(&rotatedPlace, "rotated.log.1");
	Check(os.WriteFileString(path, NewStringOf("kept\n"), (FileOptions){}) == nil);
	LogRef log;
	Check(logs.New(memory.System(), (LogOptions){.To = logs.ToFile, .Path = path}, &log) == nil);
	logs.Write(log, logs.Info, Formatted("before"));
	Check(os.Rename(path, rotated) == nil);	// what logrotate does
	logs.Write(log, logs.Info, Formatted("still to the moved file"));
	Check(logs.Reopen(log) == nil);
	logs.Write(log, logs.Info, Formatted("after"));
	logs.Delete(&log);

	Lines old = Read(rotated);
	Check(old.count == 3 && strings.Equal(old.lines[0], NewStringOf("kept")) && strings.Equal(old.lines[1], NewStringOf("info before")));
	Check(strings.Equal(old.lines[2], NewStringOf("info still to the moved file")));
	Lines fresh = Read(path);
	Check(fresh.count == 1 && strings.Equal(fresh.lines[0], NewStringOf("info after")));  // no name: none in the line
	Forget(&old);
	Forget(&fresh);
	Check(os.Remove(path) == nil && os.Remove(rotated) == nil);
}

Test(cframework/logs, ALongLineIsCutAndSaysSo) {
	TestPath place;
	string path = Place(&place, "long.log");
	char text[5000];
	memset(text, 'x', sizeof(text));
	LogRef log;
	Check(logs.New(memory.System(), (LogOptions){.To = logs.ToFile, .Path = path}, &log) == nil);
	logs.Write(log, logs.Info, Formatted("{}", FormatString((string){text, sizeof(text)})));
	logs.Write(log, logs.Info, Formatted("short"));
	logs.Delete(&log);
	Lines read = Read(path);
	Check(read.count == 2);
	Check(read.lines[0].Length < 2048 && strings.HasSuffix(read.lines[0], NewStringOf(" [cut]")));
	Check(strings.Equal(read.lines[1], NewStringOf("info short")));
	Forget(&read);
	Check(os.Remove(path) == nil);
}

// lines from several threads at once are each written whole
typedef struct {
	LogRef log;
	int32 number;
} Writer;
DefineRef(Writer);

enum { writers = 4, linesEach = 12 };

static error WriteLines(pointer context) {
	WriterRef writer = context;
	for (int32 i = 0; i < linesEach; i++) {
		logs.Write(writer->log, logs.Info, Formatted("writer {} line {} ends here", FormatInt(writer->number), FormatInt(i)));
	}
	return nil;
}

Test(cframework/logs, ThreadsWriteWholeLines) {
	TestPath place;
	string path = Place(&place, "threads.log");
	LogRef log;
	Check(logs.New(memory.System(), (LogOptions){.To = logs.ToFile, .Path = path}, &log) == nil);
	Writer each[writers];
	ThreadRef running[writers];
	for (int32 i = 0; i < writers; i++) {
		each[i] = (Writer){log, i};
		running[i] = threads.New(memory.System(), WriteLines, &each[i], (ThreadOptions){});
	}
	for (int32 i = 0; i < writers; i++) {
		Check(threads.Wait(running[i]) == nil);
		threads.Delete(&running[i]);
	}
	logs.Delete(&log);
	Lines read = Read(path);
	Check(read.count == writers * linesEach);
	usize whole = 0;
	for (usize i = 0; i < read.count; i++) {
		whole += strings.HasPrefix(read.lines[i], NewStringOf("info writer ")) && strings.HasSuffix(read.lines[i], NewStringOf(" ends here"));
	}
	Check(whole == read.count);
	Forget(&read);
	Check(os.Remove(path) == nil);
}

Test(cframework/logs, AServerGetsOneDatagramPerLine) {
	SocketRef server;
	Check(net.NewSocket(memory.System(), &server, net.Udp, net.IPv4) == nil);
	Check(net.Bind(server, net.LoopbackAddress(net.IPv4, 0)) == nil);
	Address at;
	Check(net.LocalAddress(server, &at) == nil);
	net.SetTimeouts(server, 5 * chrono.Second, 0);
	LogRef log;
	Check(logs.New(memory.System(), (LogOptions){.Name = NewStringOf("device"), .To = logs.ToServer, .Server = at}, &log) == nil);
	logs.Write(log, logs.Warning, Formatted("link down"));
	byte buffer[256];
	usize count = 0;
	Check(net.Receive(server, NewArrayOf(byte, buffer), &count) == nil);
	string received = {(char const*)buffer, count};
	Check(strings.HasSuffix(received, NewStringOf(" warning device: link down")));	// no line end: a datagram is a line
	logs.Delete(&log);
	net.DeleteSocket(&server);
}

Test(cframework/logs, SyslogIsUnixOnly) {
	LogRef log;
	error err = logs.New(memory.System(), (LogOptions){.Name = NewStringOf("cframework-test"), .To = logs.ToSyslog, .Level = logs.Debug}, &log);
#if defined(cframework_os_windows)
	Check(err == errors.NotSupported && log == nil);
#else
	Check(err == nil);
	logs.Write(log, logs.Debug, Formatted("a test line from cframework's log tests"));
	logs.Delete(&log);
#endif
}

Test(cframework/logs, ProblemsAreErrors) {
	TestPath place;
	LogRef log = nil;
	Check(logs.New(memory.System(), (LogOptions){.To = logs.ToFile, .Path = Place(&place, "missing/folder.log")}, &log) == errors.NotFound);
	Check(log == nil);

	MemoryCheckRef check = memory.NewCheck(memory.System());
	for (usize failing = 1; failing <= 4; failing++) {
		memory.CheckFailAllocation(check, failing);
		error err = logs.New(memory.CheckAllocator(check), (LogOptions){.To = logs.ToFile, .Path = Place(&place, "memory.log")}, &log);
		Check(err == nil || err == errors.OutOfMemory);
		logs.Delete(&log);
	}
	Check(memory.CheckReport(check) == 0);
	memory.DeleteCheck(&check);
	(void)!os.Remove(Place(&place, "memory.log"));
}
