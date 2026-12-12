//
// time: the monotonic clock measures, the wall clock is for people, and their types keep them apart.
//
//		brick build && output/linux-amd64-debug/time
//

#include <cframework/chrono>
#include <cframework/os>
#include <cframework/runtime>
#include <cframework/strings>

error Main() {
	// durations are nanoseconds, written in their units
	Duration keepalive = 5 * chrono.Minute + 30 * chrono.Second;
	os.WriteStdout(strings.Format("a keepalive of {}, which is {} seconds\n", FormatDuration(keepalive), FormatInt(keepalive / chrono.Second)));

	// the monotonic clock: an Instant never goes back, whatever happens to the wall clock
	auto started = chrono.Now();
	chrono.Sleep(50 * chrono.Millisecond);
	os.WriteStdout(strings.Format("slept {}\n", FormatDuration(chrono.Since(started))));
	auto deadline = chrono.Add(chrono.Now(), 2 * chrono.Second);
	os.WriteStdout(strings.Format("a deadline {} away\n", FormatDuration(chrono.Until(deadline))));

	// the wall clock: a Time, for logs and people, in RFC 3339
	os.WriteStdout(strings.Format("it is {}\n", FormatTime(chrono.WallNow())));

	// durations from text, as a command line or a settings file gives them
	Duration timeout = 0;
	error err = chrono.ParseDuration(NewStringOf("1h2m3.5s"), &timeout);
	if (err != nil) {
		return err;
	}
	os.WriteStdout(strings.Format("1h2m3.5s is {}, or {} ms\n", FormatDuration(timeout), FormatInt(timeout / chrono.Millisecond)));
	return nil;
}
