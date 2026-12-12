#include <cframework/chrono>

// RFC 3339 in UTC from nanoseconds since 1970, without gmtime: the calendar date comes from Howard Hinnant's
// civil_from_days, which is exact for every day an int64 of nanoseconds can reach (1677 to 2262), on every
// platform, without the C library's time_t limits or its non-thread-safe buffers.

static void timeDigits(char* at, uint64 value, usize count) {
	for (usize i = count; i > 0; i--) {
		at[i - 1] = (char)('0' + value % 10);
		value /= 10;
	}
}

void cframeworkFormatTimeWrite(StringBuilderRef builder, FormatValueRefMC value, AllocationSiteRefMC site) {
	int64 nanoseconds = value->value.integer;
	int64 const perSecond = 1000000000;
	int64 const perDay = 86400;

	// floor division, so times before 1970 land on the right day and second
	int64 seconds = nanoseconds / perSecond;
	int64 fraction = nanoseconds % perSecond;
	if (fraction < 0) {
		fraction += perSecond;
		seconds--;
	}
	int64 days = seconds / perDay;
	int64 secondOfDay = seconds % perDay;
	if (secondOfDay < 0) {
		secondOfDay += perDay;
		days--;
	}

	// civil_from_days
	int64 shifted = days + 719468;
	int64 era = (shifted >= 0 ? shifted : shifted - 146096) / 146097;
	int64 dayOfEra = shifted - era * 146097;												   // [0, 146096]
	int64 yearOfEra = (dayOfEra - dayOfEra / 1460 + dayOfEra / 36524 - dayOfEra / 146096) / 365;  // [0, 399]
	int64 dayOfYear = dayOfEra - (365 * yearOfEra + yearOfEra / 4 - yearOfEra / 100);			   // [0, 365]
	int64 monthIndex = (5 * dayOfYear + 2) / 153;												   // [0, 11], from March
	int64 day = dayOfYear - (153 * monthIndex + 2) / 5 + 1;
	int64 month = monthIndex < 10 ? monthIndex + 3 : monthIndex - 9;
	int64 year = yearOfEra + era * 400 + (month <= 2 ? 1 : 0);

	char text[] = "0000-00-00T00:00:00.000000000Z";
	timeDigits(text, (uint64)year, 4);
	timeDigits(text + 5, (uint64)month, 2);
	timeDigits(text + 8, (uint64)day, 2);
	timeDigits(text + 11, (uint64)(secondOfDay / 3600), 2);
	timeDigits(text + 14, (uint64)(secondOfDay / 60 % 60), 2);
	timeDigits(text + 17, (uint64)(secondOfDay % 60), 2);
	timeDigits(text + 20, (uint64)fraction, 9);
	cframeworkStringBuilderAppend(builder, (string){text, sizeof(text) - 1}, site);
}

// a task sleeps by waiting on its loop, so the loop's other tasks run meanwhile; a wake that is not the timer's (a
// stale one) only means waiting again for the rest
bool cframeworkSleepInTask(Duration duration) {
	if (cframeworkCurrentTask() == nil) {
		return false;
	}
	Instant deadline = chrono.Add(chrono.Now(), duration);
	for (Duration left = duration; left > 0; left = chrono.Until(deadline)) {
		if (cframeworkTaskHooksInstalled()->park(left, false) == errors.Cancelled) {
			break;
		}
	}
	return true;
}

