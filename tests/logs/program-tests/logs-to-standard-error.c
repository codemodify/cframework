// expect exit: 0
// expect stderr: error logs-to-standard-error: the disk is full
// expect stderr: info logs-to-standard-error: 3 retries left
#include <cframework/logs>
#include <cframework/runtime>

error Main() {
	AllocatorRef allocator = runtime.Allocator();
	LogRef log;
	error err = logs.New(allocator, (LogOptions){.Name = NewStringOf("logs-to-standard-error")}, &log);
	if (err != nil) {
		return err;
	}
	logs.Write(log, logs.Error, Formatted("the disk is full"));
	logs.Write(log, logs.Info, Formatted("{} retries left", FormatInt(3)));
	logs.Write(log, logs.Debug, Formatted("below the level: not written"));
	logs.Delete(&log);
	return nil;
}
