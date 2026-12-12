#include <cframework/testing>

#include <cframework/chrono>
#include <cframework/strconv>
#include <cframework/strings>

static bool DurationIs(string text, Duration expected) {
	Duration value = -1;
	return chrono.ParseDuration(text, &value) == nil && value == expected;
}

static bool DurationFails(string text) {
	Duration value = 42;
	return chrono.ParseDuration(text, &value) != nil && value == 42;
}

Test(cframework/chrono, ParseDurationAsGoDoes) {	// the cases of Go's own time package tests
	Check(DurationIs(NewStringOf("0"), 0));
	Check(DurationIs(NewStringOf("5s"), 5 * chrono.Second));
	Check(DurationIs(NewStringOf("30s"), 30 * chrono.Second));
	Check(DurationIs(NewStringOf("1478s"), 1478 * chrono.Second));
	Check(DurationIs(NewStringOf("-5s"), -5 * chrono.Second));
	Check(DurationIs(NewStringOf("+5s"), 5 * chrono.Second));
	Check(DurationIs(NewStringOf("-0"), 0));
	Check(DurationIs(NewStringOf("+0"), 0));
	Check(DurationIs(NewStringOf("5.0s"), 5 * chrono.Second));
	Check(DurationIs(NewStringOf("5.6s"), 5 * chrono.Second + 600 * chrono.Millisecond));
	Check(DurationIs(NewStringOf("5.s"), 5 * chrono.Second));
	Check(DurationIs(NewStringOf(".5s"), 500 * chrono.Millisecond));
	Check(DurationIs(NewStringOf("1.004s"), 1 * chrono.Second + 4 * chrono.Millisecond));
	Check(DurationIs(NewStringOf("100.00100s"), 100 * chrono.Second + 1 * chrono.Millisecond));
	Check(DurationIs(NewStringOf("10ns"), 10 * chrono.Nanosecond));
	Check(DurationIs(NewStringOf("11us"), 11 * chrono.Microsecond));
	Check(DurationIs(NewStringOf("12\xC2\xB5s"), 12 * chrono.Microsecond));
	Check(DurationIs(NewStringOf("12\xCE\xBCs"), 12 * chrono.Microsecond));
	Check(DurationIs(NewStringOf("13ms"), 13 * chrono.Millisecond));
	Check(DurationIs(NewStringOf("15m"), 15 * chrono.Minute));
	Check(DurationIs(NewStringOf("16h"), 16 * chrono.Hour));
	Check(DurationIs(NewStringOf("3h30m"), 3 * chrono.Hour + 30 * chrono.Minute));
	Check(DurationIs(NewStringOf("10.5s4m"), 4 * chrono.Minute + 10 * chrono.Second + 500 * chrono.Millisecond));
	Check(DurationIs(NewStringOf("-2m3.4s"), -(2 * chrono.Minute + 3 * chrono.Second + 400 * chrono.Millisecond)));
	Check(DurationIs(NewStringOf("1h2m3s4ms5us6ns"), 1 * chrono.Hour + 2 * chrono.Minute + 3 * chrono.Second + 4 * chrono.Millisecond + 5 * chrono.Microsecond + 6 * chrono.Nanosecond));
	Check(DurationIs(NewStringOf("39h9m14.425s"), 39 * chrono.Hour + 9 * chrono.Minute + 14 * chrono.Second + 425 * chrono.Millisecond));
	Check(DurationIs(NewStringOf("52763797000ns"), 52763797000 * chrono.Nanosecond));
	Check(DurationIs(NewStringOf("0.3333333333333333333h"), 20 * chrono.Minute));
	Check(DurationIs(NewStringOf("9007199254740993ns"), 9007199254740993 * chrono.Nanosecond));
	Check(DurationIs(NewStringOf("9223372036854775807ns"), int64Max));
	Check(DurationIs(NewStringOf("9223372036854775.807us"), int64Max));
	Check(DurationIs(NewStringOf("9223372036s854ms775us807ns"), int64Max));
	Check(DurationIs(NewStringOf("-9223372036854775808ns"), int64Min));
	Check(DurationIs(NewStringOf("-9223372036854775.808us"), int64Min));
	Check(DurationIs(NewStringOf("-9223372036s854ms775us808ns"), int64Min));
	Check(DurationIs(NewStringOf("0.100000000000000000000h"), 6 * chrono.Minute));
	Check(DurationIs(NewStringOf("0.830103483285477580700h"), 49 * chrono.Minute + 48 * chrono.Second + 372539827 * chrono.Nanosecond));
}

Test(cframework/chrono, ParseDurationRefusesWhatGoRefuses) {
	Check(DurationFails(NewStringOf("")));
	Check(DurationFails(NewStringOf("3")));	 // no unit
	Check(DurationFails(NewStringOf("-")));
	Check(DurationFails(NewStringOf("s")));
	Check(DurationFails(NewStringOf(".")));
	Check(DurationFails(NewStringOf("-.")));
	Check(DurationFails(NewStringOf(".s")));
	Check(DurationFails(NewStringOf("+.s")));
	Check(DurationFails(NewStringOf("1d")));  // no such unit
	Check(DurationFails(NewStringOf("\x85\x85")));
	Check(DurationFails(NewStringOf("\xff" "ff")));
	Check(DurationFails(NewStringOf("9223372036854775808ns")));
	Check(DurationFails(NewStringOf("9223372036854775.808us")));
	Check(DurationFails(NewStringOf("9223372036854ms775us808ns")));
	Check(DurationFails(NewStringOf("-9223372036854775809ns")));

	Duration value;
	Check(chrono.ParseDuration(NewStringOf("1d"), &value) == strconv.ErrSyntax);
	Check(chrono.ParseDuration(NewStringOf("9223372036854775808ns"), &value) == strconv.ErrRange);
}

Test(cframework/chrono, ParsedDurationsFormatBack) {
	Duration value;
	Check(chrono.ParseDuration(NewStringOf("1h30m"), &value) == nil);
	byte storage[32];
	StringBuilder builder = strings.NewBuilderOf(NewArrayOf(byte, storage), nil, (StringBuilderOptions){});
	strings.AppendFormat(&builder, "{}", FormatDuration(value));
	Check(strings.Equal(strings.Text(&builder), NewStringOf("1h30m0s")));
}
