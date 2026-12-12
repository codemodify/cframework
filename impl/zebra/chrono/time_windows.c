#define WIN32_LEAN_AND_MEAN

#include <cframework/chrono>

#if defined(cframework_os_windows)

#include <windows.h>

// The monotonic clock is the performance counter, converted to nanoseconds without overflowing: whole seconds and
// the rest apart. The wall clock is the precise system time (Windows 8 and later), in 100-nanosecond steps since
// 1601. Sleep waits on a high-resolution waitable timer where Windows has one (Windows 10 1803), since Sleep alone
// rounds to the system tick (often 15.6 ms); a millisecond Sleep otherwise.

static int64 const ticksFrom1601To1970 = 116444736000000000LL;  // in 100-nanosecond steps

Instant cframework_chrono_Now(void) {
	static LARGE_INTEGER frequency;	 // written once, the same value by every thread that gets here first
	if (frequency.QuadPart == 0) {
		QueryPerformanceFrequency(&frequency);
	}
	LARGE_INTEGER counter;
	QueryPerformanceCounter(&counter);
	int64 seconds = counter.QuadPart / frequency.QuadPart;
	int64 rest = counter.QuadPart % frequency.QuadPart;
	Instant now = {seconds * chrono.Second + rest * chrono.Second / frequency.QuadPart};
	return now;
}

Time cframework_chrono_WallNow(void) {
	FILETIME now;
	GetSystemTimePreciseAsFileTime(&now);
	int64 ticks = (int64)(((uint64)now.dwHighDateTime << 32) | now.dwLowDateTime);
	Time time = {(ticks - ticksFrom1601To1970) * 100};
	return time;
}

#if !defined(CREATE_WAITABLE_TIMER_HIGH_RESOLUTION)
#define CREATE_WAITABLE_TIMER_HIGH_RESOLUTION 0x00000002
#endif

void cframework_chrono_Sleep(Duration duration) {
	if (duration <= 0 || cframeworkSleepInTask(duration)) {
		return;
	}
	HANDLE timer = CreateWaitableTimerExW(nil, nil, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
	while (duration > 0) {
		Duration chunk = duration < 24 * chrono.Hour ? duration : 24 * chrono.Hour;
		if (timer != nil) {
			LARGE_INTEGER due;
			due.QuadPart = -(chunk + 99) / 100;	 // relative, in 100-nanosecond steps, rounded up
			if (SetWaitableTimer(timer, &due, 0, nil, nil, FALSE)) {
				WaitForSingleObject(timer, INFINITE);
			}
		} else {
			SleepEx((DWORD)((chunk + chrono.Millisecond - 1) / chrono.Millisecond), FALSE);
		}
		duration -= chunk;
	}
	if (timer != nil) {
		CloseHandle(timer);
	}
}

#endif
