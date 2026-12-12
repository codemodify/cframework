#include <cframework/testing>

#include <cframework/chrono>
#include <cframework/strings>

static bool Writes(Time time, string expected) {
	byte storage[64];
	StringBuilder builder = strings.NewBuilderOf(NewArrayOf(byte, storage), nil, (StringBuilderOptions){});
	strings.AppendFormat(&builder, "{}", FormatTime(time));
	return strings.Equal(strings.Text(&builder), expected);
}

static Time At(int64 nanoseconds) {
	Time time = {nanoseconds};
	return time;
}

Test(cframework/chrono, InstantsNeverGoBack) {
	Instant previous = chrono.Now();
	for (int32 i = 0; i < 1000; i++) {
		Instant now = chrono.Now();
		Check(now.nanoseconds >= previous.nanoseconds);
		previous = now;
	}
}

Test(cframework/chrono, SleepWaitsAtLeastItsDuration) {
	Instant started = chrono.Now();
	chrono.Sleep(20 * chrono.Millisecond);
	Duration slept = chrono.Since(started);
	Check(slept >= 20 * chrono.Millisecond);
	Check(slept < 2 * chrono.Second);	// generous: the machine may be busy
}

Test(cframework/chrono, SleepOfNothingReturnsAtOnce) {
	Instant started = chrono.Now();
	chrono.Sleep(0);
	chrono.Sleep(-5 * chrono.Second);
	Check(chrono.Since(started) < 100 * chrono.Millisecond);
}

Test(cframework/chrono, DeadlinesCountDown) {
	Instant deadline = chrono.Add(chrono.Now(), 1 * chrono.Hour);
	Duration left = chrono.Until(deadline);
	Check(left > 59 * chrono.Minute && left <= 1 * chrono.Hour);
	Instant past = chrono.Add(chrono.Now(), -1 * chrono.Second);
	Check(chrono.Until(past) < 0);
}

Test(cframework/chrono, FarDeadlinesDoNotOverflow) {
	Instant forever = chrono.Add(chrono.Now(), int64Max);
	Check(forever.nanoseconds == int64Max);
	Check(chrono.Until(forever) > 100 * 365 * 24 * chrono.Hour);
	Instant early = {-5};
	Instant longAgo = chrono.Add(early, int64Min);	// below the end of int64: held there
	Check(longAgo.nanoseconds == int64Min);
	Check(chrono.Since(longAgo) == int64Max);  // also held at the end, not wrapped round to a negative
}

Test(cframework/chrono, TheWallClockIsNow) {
	Time now = chrono.WallNow();
	Check(now.nanoseconds > 1704067200 * chrono.Second);  // after 2024-01-01
	Check(now.nanoseconds < 4102444800 * chrono.Second);  // before 2100-01-01
}

Test(cframework/chrono, TimesAreWrittenAsRFC3339) {  // expected values from Python's datetime
	Check(Writes(At(0), NewStringOf("1970-01-01T00:00:00.000000000Z")));
	Check(Writes(At(1700000000123456789LL), NewStringOf("2023-11-14T22:13:20.123456789Z")));
	Check(Writes(At(1709208000 * chrono.Second), NewStringOf("2024-02-29T12:00:00.000000000Z")));
	Check(Writes(At(951782400 * chrono.Second + 1), NewStringOf("2000-02-29T00:00:00.000000001Z")));
	Check(Writes(At(4107542400 * chrono.Second), NewStringOf("2100-03-01T00:00:00.000000000Z")));	// 2100 has no 29 February
	Check(Writes(At(-1), NewStringOf("1969-12-31T23:59:59.999999999Z")));
	Check(Writes(At(int64Max), NewStringOf("2262-04-11T23:47:16.854775807Z")));
	Check(Writes(At(int64Min), NewStringOf("1677-09-21T00:12:43.145224192Z")));
}

Test(cframework/chrono, TimesSitInsideOtherText) {
	byte storage[96];
	StringBuilder builder = strings.NewBuilderOf(NewArrayOf(byte, storage), nil, (StringBuilderOptions){});
	strings.AppendFormat(&builder, "[{}] {} after {}", FormatTime(At(0)), FormatString(NewStringOf("connected")), FormatDuration(1500 * chrono.Millisecond));
	Check(strings.Equal(strings.Text(&builder), NewStringOf("[1970-01-01T00:00:00.000000000Z] connected after 1.5s")));
}
