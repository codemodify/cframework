// POSIX clocks and nanosleep; asked for before any system header, since the build is strict C99
#define _POSIX_C_SOURCE 200809L

#include <cframework/chrono>

#if defined(cframework_os_unix)

#include <errno.h>
#include <time.h>

// CLOCK_MONOTONIC never jumps when the system time is changed and does not count time the machine is suspended,
// as with Go's monotonic clock. CLOCK_REALTIME is the wall clock.

static int64 timeRead(clockid_t clock) {
	struct timespec now;
	if (clock_gettime(clock, &now) != 0) {
		Panic("clock_gettime failed");	// only possible for a clock the OS does not have: a broken build
	}
	return (int64)now.tv_sec * 1000000000 + (int64)now.tv_nsec;
}

Instant cframework_chrono_Now(void) {
	Instant now = {timeRead(CLOCK_MONOTONIC)};
	return now;
}

Time cframework_chrono_WallNow(void) {
	Time now = {timeRead(CLOCK_REALTIME)};
	return now;
}

// at most a day per nanosleep, so the seconds always fit a 32-bit time_t
void cframework_chrono_Sleep(Duration duration) {
	if (duration > 0 && cframeworkSleepInTask(duration)) {
		return;
	}
	while (duration > 0) {
		Duration chunk = duration < 24 * chrono.Hour ? duration : 24 * chrono.Hour;
		struct timespec left = {(time_t)(chunk / chrono.Second), (long)(chunk % chrono.Second)};
		while (nanosleep(&left, &left) != 0 && errno == EINTR) {
			// a signal woke the thread early: sleep the rest
		}
		duration -= chunk;
	}
}

#endif
