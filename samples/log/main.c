//
// log: lines with a level, to standard error (the journal's form under systemd), a file, syslog or a server.
//
//		brick build && output/linux-amd64-debug/log
//

#include <cframework/logs>
#include <cframework/os>
#include <cframework/runtime>
#include <cframework/strings>

error Main() {
	AllocatorRef allocator = runtime.Allocator();
	// to standard error, every level; the values are formatted by type, as everywhere
	LogRef log;
	error err = logs.New(allocator, (LogOptions){.Name = NewStringOf("log-sample"), .Level = logs.Debug}, &log);
	if (err != nil) {
		return err;
	}
	logs.Write(log, logs.Info, Formatted("listening on {}", FormatAddress(net.LoopbackAddress(net.IPv4, 5959))));
	logs.Write(log, logs.Warning, Formatted("the relay did not answer; trying again in {}", FormatDuration(2 * chrono.Second)));
	logs.Write(log, logs.Error, Formatted("giving up: {}", FormatError(errors.Timeout)));
	logs.Write(log, logs.Debug, Formatted("3 sessions open"));
	logs.Delete(&log);

	// to a file, at Info: the Debug line below costs one comparison and is not written
	auto path = NewStringOf("log-sample.log");
	err = logs.New(allocator, (LogOptions){.Name = NewStringOf("log-sample"), .Level = logs.Info, .To = logs.ToFile, .Path = path}, &log);
	if (err != nil) {
		return err;
	}
	logs.Write(log, logs.Info, Formatted("written to a file"));
	logs.Write(log, logs.Debug, Formatted("not written: below the level"));
	err = logs.Reopen(log);	 // after logrotate moved the file away, by custom on SIGHUP
	logs.Delete(&log);
	byteArray written = {};
	err = err != nil ? err : os.ReadFile(allocator, path, &written);
	if (err == nil) {
		os.WriteStdout(strings.Format("the file holds: {}\n", FormatString(strings.TrimSpace(StringOfBytes(written)))));
	}
	byteArrayDelete(allocator, &written);
	error removed = os.Remove(path);
	return err != nil ? err : removed;
}
