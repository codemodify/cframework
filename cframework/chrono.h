#ifndef cframework_chrono_h
#define cframework_chrono_h

//
// cframework/chrono: two clocks, kept apart by their types, and sleeping.
// design.md section 12 ("Time"); under-the-hood.md section 1 ("Time").
//
//		Instant started = chrono.Now();									// monotonic: how long, deadlines
//		strings.AppendFormat(&line, "took {}", FormatDuration(chrono.Since(started)));
//
//		Instant deadline = chrono.Add(chrono.Now(), 30 * chrono.Second);
//		while (chrono.Until(deadline) > 0) { ... }
//
//		strings.AppendFormat(&line, "{} connected", FormatTime(chrono.WallNow()));	// wall clock: 2026-10-24T13:45:07.123456789Z
//
// The monotonic clock never jumps when the system time is changed, so deadlines and measurements use Instant.
// The wall clock is UTC only, written as RFC 3339; there are no time zones.
//

#include <cframework/strings>
#include <cframework/types>

typedef struct {
	int64 nanoseconds;	// since an arbitrary start: only differences between instants mean anything
} Instant;
DefineRef(Instant);

typedef struct {
	int64 nanoseconds;	// since 1970-01-01T00:00:00Z
} Time;
DefineRef(Time);

Instant cframework_chrono_Now(void);
Time cframework_chrono_WallNow(void);

// suspends the calling thread for at least `duration`; 0 or less returns at once
void cframework_chrono_Sleep(Duration duration);	 // inside a task, only the task waits; a cancellation ends it early

// for the platforms' Sleep: sleeps as a task, if this is one, and says so
bool cframeworkSleepInTask(Duration duration);

// a + b, held at the ends of int64 instead of overflowing: a deadline far in the future stays far in the future
static inline int64 cframeworkSaturatingAdd(int64 a, int64 b) {
	if (b > 0 && a > int64Max - b) {
		return int64Max;
	}
	if (b < 0 && a < int64Min - b) {
		return int64Min;
	}
	return a + b;
}

// a - b, held at the ends of int64 the same way
static inline int64 cframeworkSaturatingSubtract(int64 a, int64 b) {
	if (b < 0 && a > int64Max + b) {
		return int64Max;
	}
	if (b > 0 && a < int64Min + b) {
		return int64Min;
	}
	return a - b;
}

static inline Instant cframework_chrono_Add(Instant instant, Duration duration) {
	Instant later = {cframeworkSaturatingAdd(instant.nanoseconds, duration)};
	return later;
}

// how long since `start`
static inline Duration cframework_chrono_Since(Instant start) { return cframeworkSaturatingSubtract(cframework_chrono_Now().nanoseconds, start.nanoseconds); }

// how long until `deadline`; negative once it has passed
static inline Duration cframework_chrono_Until(Instant deadline) { return cframeworkSaturatingSubtract(deadline.nanoseconds, cframework_chrono_Now().nanoseconds); }

// RFC 3339 in UTC, always with nine decimals: 2026-10-24T13:45:07.123456789Z
void cframeworkFormatTimeWrite(StringBuilderRef builder, FormatValueRefMC value, AllocationSiteRefMC site);

static inline FormatValue FormatTime(Time time) { return cframeworkFormatWith(cframeworkFormatTimeWrite, time.nanoseconds, nil); }

// Go's syntax, as Go's time.ParseDuration: "1h30m", "250ms", "-1.5s", "0". strconv.ErrSyntax or strconv.ErrRange;
// on an error the value is left as it was.
[[nodiscard]] error cframework_chrono_ParseDuration(string text, DurationRef value);

// ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~
// The package: cframework_chrono_<Name> above is called or read as chrono.<Name>. The table is constant, so an
// optimised build calls the functions directly and folds the constants.

typedef struct {
	typeof(cframework_chrono_ParseDuration)* ParseDuration cframeworkMustUse;
	typeof(cframework_chrono_Now)* Now;
	typeof(cframework_chrono_WallNow)* WallNow;
	typeof(cframework_chrono_Sleep)* Sleep;
	typeof(cframework_chrono_Add)* Add;
	typeof(cframework_chrono_Since)* Since;
	typeof(cframework_chrono_Until)* Until;
	Duration Nanosecond;
	Duration Microsecond;
	Duration Millisecond;
	Duration Second;
	Duration Minute;
	Duration Hour;
} cframeworkChronoPackage;

[[maybe_unused]] static cframeworkChronoPackage const chrono = {
	.ParseDuration = cframework_chrono_ParseDuration,
	.Now = cframework_chrono_Now,
	.WallNow = cframework_chrono_WallNow,
	.Sleep = cframework_chrono_Sleep,
	.Add = cframework_chrono_Add,
	.Since = cframework_chrono_Since,
	.Until = cframework_chrono_Until,
	.Nanosecond = cframework_chrono_Nanosecond,
	.Microsecond = cframework_chrono_Microsecond,
	.Millisecond = cframework_chrono_Millisecond,
	.Second = cframework_chrono_Second,
	.Minute = cframework_chrono_Minute,
	.Hour = cframework_chrono_Hour,
};

#endif
