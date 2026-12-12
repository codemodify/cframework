#include <cframework/testing>

#include <cframework/chrono>
#include <cframework/memory>
#include <cframework/strings>

#include <string.h>

static bool Says(StringBuilderRefMC builder, string expected) { return strings.Equal(strings.Text(builder), expected); }

// ~~~~ the two forms and the options

Test(cframework/strings, BuildersGrowFromTheirAllocator) {
	MemoryCheckRef check = memory.NewCheck(memory.System());
	StringBuilder builder = strings.NewBuilder(memory.CheckAllocator(check), (StringBuilderOptions){});
	for (int32 i = 0; i < 20; i++) {
		strings.Append(&builder, NewStringOf("some text "));  // 200 bytes: past the first 64
	}
	Check(strings.Text(&builder).Length == 200);
	Check(!strings.Full(&builder));
	strings.DeleteBuilder(&builder);
	Check(memory.CheckReport(check) == 0);
	memory.DeleteCheck(&check);
}

Test(cframework/strings, BuildersInStorageStopWhenFull) {
	byte storage[8];
	StringBuilder builder = strings.NewBuilderOf(NewArrayOf(byte, storage), nil, (StringBuilderOptions){});
	strings.Append(&builder, NewStringOf("hello"));
	strings.Append(&builder, NewStringOf("world"));
	Check(Says(&builder, NewStringOf("hellowor")));	 // what fits, then full
	Check(strings.Full(&builder));
	strings.Append(&builder, NewStringOf("!"));  // full stays full: nothing more is added
	Check(Says(&builder, NewStringOf("hellowor")));
	strings.DeleteBuilder(&builder);
}

Test(cframework/strings, BuildersInStorageMoveToTheirAllocator) {
	MemoryCheckRef check = memory.NewCheck(memory.System());
	byte storage[8];
	StringBuilder builder = strings.NewBuilderOf(NewArrayOf(byte, storage), memory.CheckAllocator(check), (StringBuilderOptions){});
	strings.Append(&builder, NewStringOf("short"));
	Check(strings.Text(&builder).Data == (charRef)storage);	// no allocation for short text
	strings.Append(&builder, NewStringOf(" and then much longer"));
	Check(Says(&builder, NewStringOf("short and then much longer")));
	Check(strings.Text(&builder).Data != (charRef)storage);
	Check(!strings.Full(&builder));
	strings.DeleteBuilder(&builder);
	Check(memory.CheckReport(check) == 0);
	memory.DeleteCheck(&check);
}

Test(cframework/strings, BuildersStopAtTheirLimit) {
	MemoryCheckRef check = memory.NewCheck(memory.System());
	StringBuilder builder = strings.NewBuilder(memory.CheckAllocator(check), (StringBuilderOptions){.Capacity = 4, .GrowBy = 4, .Limit = 10});
	strings.Append(&builder, NewStringOf("0123456789ABCDEF"));
	Check(Says(&builder, NewStringOf("0123456789")));
	Check(strings.Full(&builder));
	strings.DeleteBuilder(&builder);
	memory.DeleteCheck(&check);
}

Test(cframework/strings, BuildersRememberRunningOutOfMemory) {
	MemoryCheckRef check = memory.NewCheck(memory.System());
	StringBuilder builder = strings.NewBuilder(memory.CheckAllocator(check), (StringBuilderOptions){.Capacity = 4});
	memory.CheckFailAllocation(check, 1);
	strings.Append(&builder, NewStringOf("longer than four"));
	Check(strings.Full(&builder));
	Check(strings.Text(&builder).Length == 4);  // what fitted before memory ran out
	strings.DeleteBuilder(&builder);
	Check(memory.CheckReport(check) == 0);
	memory.DeleteCheck(&check);
}

static void BuildAndForget(AllocatorRef allocator) {
	Deferred(strings, DeleteBuilder) StringBuilder builder = strings.NewBuilder(allocator, (StringBuilderOptions){.Capacity = 2});
	strings.AppendFormat(&builder, "{} {}", FormatUint(1), FormatUint(2));
}

Test(cframework/strings, DeferredDeletesBuilders) {
	MemoryCheckRef check = memory.NewCheck(memory.System());
	BuildAndForget(memory.CheckAllocator(check));
	Check(memory.CheckReport(check) == 0);
	memory.DeleteCheck(&check);
}

// ~~~~ formatting

static StringBuilder FixedBuilder(byteArray storage) { return strings.NewBuilderOf(storage, nil, (StringBuilderOptions){}); }

Test(cframework/strings, FormatGivesTheTextWithoutAllocating) {
	string line = strings.Format("connect {}:{} failed: {}", FormatString(NewStringOf("relay.example.com")), FormatUint(5959),
								 FormatError(errors.Timeout));
	Check(strings.Equal(line, NewStringOf("connect relay.example.com:5959 failed: timeout")));
	string again = strings.Format("{} and {}", FormatInt(1), FormatInt(2));	 // a room of its own
	Check(strings.Equal(again, NewStringOf("1 and 2")) && strings.Equal(line, NewStringOf("connect relay.example.com:5959 failed: timeout")));
	Check(strings.Format("no values").Length == 9);
}

Test(cframework/strings, FormatCutsALongTextAtOneKilobyte) {
	char long_[3000];
	memset(long_, 'x', sizeof(long_));
	string line = strings.Format("<{}>", FormatString((string){long_, sizeof(long_)}));
	Check(line.Length == 1024 && line.Data[0] == '<' && line.Data[1023] == 'x');
}

Test(cframework/strings, FormatFillsPlaceholdersInOrder) {
	byte storage[128];
	StringBuilder builder = FixedBuilder(NewArrayOf(byte, storage));
	strings.AppendFormat(&builder, "connect {}:{} failed: {}", FormatString(NewStringOf("relay.example.com")), FormatUint(5959), FormatError(errors.Timeout));
	Check(Says(&builder, NewStringOf("connect relay.example.com:5959 failed: timeout")));
}

Test(cframework/strings, FormatWritesBracesWhenDoubled) {
	byte storage[64];
	StringBuilder builder = FixedBuilder(NewArrayOf(byte, storage));
	strings.AppendFormat(&builder, "{{{}}} and {{}}", FormatInt(7));
	Check(Says(&builder, NewStringOf("{7} and {}")));
}

Test(cframework/strings, FormatWithoutValues) {
	byte storage[64];
	StringBuilder builder = FixedBuilder(NewArrayOf(byte, storage));
	strings.AppendFormat(&builder, "no values here");
	Check(Says(&builder, NewStringOf("no values here")));
}

Test(cframework/strings, FormatLeavesBracesInValuesAlone) {
	byte storage[64];
	StringBuilder builder = FixedBuilder(NewArrayOf(byte, storage));
	strings.AppendFormat(&builder, "[{}]", FormatString(NewStringOf("{} is not a placeholder here")));
	Check(Says(&builder, NewStringOf("[{} is not a placeholder here]")));
}

static bool Formats(FormatValue value, string expected) {
	byte storage[256];
	StringBuilder builder = FixedBuilder(NewArrayOf(byte, storage));
	strings.AppendFormat(&builder, "{}", value);
	return Says(&builder, expected);
}

Test(cframework/strings, FormatIntegers) {
	Check(Formats(FormatInt(0), NewStringOf("0")));
	Check(Formats(FormatInt(-42), NewStringOf("-42")));
	Check(Formats(FormatInt(int64Min), NewStringOf("-9223372036854775808")));
	Check(Formats(FormatInt(int64Max), NewStringOf("9223372036854775807")));
	Check(Formats(FormatUint(uint64Max), NewStringOf("18446744073709551615")));
	Check(Formats(FormatUint(5959), NewStringOf("5959")));
}

Test(cframework/strings, HexIsPaddedNeverCut) {
	Check(Formats(FormatHex(255, 4), NewStringOf("00ff")));
	Check(Formats(FormatHex(0, 0), NewStringOf("0")));
	Check(Formats(FormatHex(0xDEADBEEF, 2), NewStringOf("deadbeef")));	 // never cut, only padded
	Check(Formats(FormatHex(uint64Max, 16), NewStringOf("ffffffffffffffff")));
}

Test(cframework/strings, FormatFloats) {
	Check(Formats(FormatFloat(3.14159, 2), NewStringOf("3.14")));
	Check(Formats(FormatFloat(-0.5, 1), NewStringOf("-0.5")));
	Check(Formats(FormatFloat(2, 0), NewStringOf("2")));
	Check(Formats(FormatFloat(1e20, 1), NewStringOf("100000000000000000000.0")));
}

Test(cframework/strings, FormatBoolsErrorsAndBytes) {
	Check(Formats(FormatBool(true), NewStringOf("true")));
	Check(Formats(FormatBool(false), NewStringOf("false")));
	Check(Formats(FormatError(nil), NewStringOf("nil")));
	Check(Formats(FormatError(errors.OutOfMemory), NewStringOf("out of memory")));
	byte packet[3] = {0x0A, 0x1B, 0xFF};
	Check(Formats(FormatBytes(NewArrayOf(byte, packet)), NewStringOf("0a 1b ff")));
	Check(Formats(FormatBytes(byteArrayView(NewArrayOf(byte, packet))), NewStringOf("0a 1b ff")));  // read-only too
	byteArray none = {nil, 0};
	Check(Formats(FormatBytes(none), NewStringOf("")));
}

Test(cframework/strings, FormatManyBytes) {
	byte packet[100];
	for (usize i = 0; i < 100; i++) {
		packet[i] = (byte)i;
	}
	MemoryCheckRef check = memory.NewCheck(memory.System());
	StringBuilder builder = strings.NewBuilder(memory.CheckAllocator(check), (StringBuilderOptions){});
	strings.AppendFormat(&builder, "{}", FormatBytes(NewArrayOf(byte, packet)));
	string text = strings.Text(&builder);
	Check(text.Length == 100 * 3 - 1);
	Check(strings.Equal(part(text, 0, 8), NewStringOf("00 01 02")));
	Check(strings.Equal(part(text, text.Length - 5, text.Length), NewStringOf("62 63")));
	strings.DeleteBuilder(&builder);
	memory.DeleteCheck(&check);
}

Test(cframework/strings, FormatDurationsAsGoDoes) {	// the cases of Go's own time package tests
	Check(Formats(FormatDuration(0), NewStringOf("0s")));
	Check(Formats(FormatDuration(1 * chrono.Nanosecond), NewStringOf("1ns")));
	Check(Formats(FormatDuration(1100 * chrono.Nanosecond), NewStringOf("1.1\xC2\xB5s")));
	Check(Formats(FormatDuration(2200 * chrono.Microsecond), NewStringOf("2.2ms")));
	Check(Formats(FormatDuration(3300 * chrono.Millisecond), NewStringOf("3.3s")));
	Check(Formats(FormatDuration(4 * chrono.Minute + 5 * chrono.Second), NewStringOf("4m5s")));
	Check(Formats(FormatDuration(4 * chrono.Minute + 5001 * chrono.Millisecond), NewStringOf("4m5.001s")));
	Check(Formats(FormatDuration(5 * chrono.Hour + 6 * chrono.Minute + 7001 * chrono.Millisecond), NewStringOf("5h6m7.001s")));
	Check(Formats(FormatDuration(8 * chrono.Minute + 1 * chrono.Nanosecond), NewStringOf("8m0.000000001s")));
	Check(Formats(FormatDuration(int64Max), NewStringOf("2562047h47m16.854775807s")));
	Check(Formats(FormatDuration(int64Min), NewStringOf("-2562047h47m16.854775808s")));
	Check(Formats(FormatDuration(-1 * chrono.Second), NewStringOf("-1s")));
	Check(Formats(FormatDuration(250 * chrono.Millisecond), NewStringOf("250ms")));
}

Test(cframework/strings, FormatPanicsOnMistakes) {
	byte storage[64];
	StringBuilder builder = FixedBuilder(NewArrayOf(byte, storage));
	CheckPanics("a format with 1 {} got 2 values", strings.AppendFormat(&builder, "{}", FormatInt(1), FormatInt(2)));
	CheckPanics("a format with 2 {} got 1 values", strings.AppendFormat(&builder, "{} {}", FormatInt(1)));
	CheckPanics("a lone { in a format", strings.AppendFormat(&builder, "oops {"));
	CheckPanics("a lone } in a format", strings.AppendFormat(&builder, "oops } here"));
	Check(strings.Text(&builder).Length == 0);  // checked before anything is written
}

// ~~~~ C strings

Test(cframework/strings, CStringsEndInZero) {
	MemoryCheckRef check = memory.NewCheck(memory.System());
	AllocatorRef allocator = memory.CheckAllocator(check);
	string url = NewStringOf("https://relay.example.com:5959");
	charArray host = strings.NewCString(allocator, part(url, 8, 25));
	Check(host.Data != nil && host.Length == 17);
	Check(host.Data[17] == 0);
	Check(strcmp(host.Data, "relay.example.com") == 0);  // straight into a C function
	strings.DeleteCString(allocator, &host);
	Check(host.Data == nil);

	charArray empty = strings.NewCString(allocator, NewStringOf(""));
	Check(empty.Data != nil && empty.Length == 0 && empty.Data[0] == 0);
	strings.DeleteCString(allocator, &empty);
	Check(memory.CheckReport(check) == 0);  // the terminator was given back too: no "wrong size"
	memory.DeleteCheck(&check);
}
