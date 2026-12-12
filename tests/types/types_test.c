#include <cframework/testing>

#include <cframework/chrono>
#include <cframework/strings>
#include <cframework/types>

// ~~~~ numbers

Test(cframework/types, NumbersHaveTheirExactSizes) {
	Check(sizeof(int8) == 1 && sizeof(int16) == 2 && sizeof(int32) == 4 && sizeof(int64) == 8);
	Check(sizeof(uint8) == 1 && sizeof(uint16) == 2 && sizeof(uint32) == 4 && sizeof(uint64) == 8);
	Check(sizeof(float32) == 4 && sizeof(float64) == 8);
	Check(sizeof(byte) == 1);
	Check(sizeof(usize) == sizeof(pointer) && sizeof(isize) == sizeof(pointer));
	Check(sizeof(uintptr) == sizeof(pointer));
}

Test(cframework/types, NumbersHaveTheirLimits) {
	Check(int8Min == -128 && int8Max == 127);
	Check(int16Min == -32768 && int16Max == 32767);
	Check(int32Max == 2147483647 && int32Min == -int32Max - 1);
	Check(int64Max == 9223372036854775807LL && int64Min == -int64Max - 1);
	Check(uint8Max == 255 && uint16Max == 65535 && uint32Max == 4294967295U);
	Check(uint64Max == 18446744073709551615ULL);
	Check(usizeMax == (usize)-1);
	Check(isizeMax > 0 && isizeMin < 0);
}

Test(cframework/types, DurationsAreNanoseconds) {
	Check(chrono.Microsecond == 1000 * chrono.Nanosecond);
	Check(chrono.Millisecond == 1000 * chrono.Microsecond);
	Check(chrono.Second == 1000 * chrono.Millisecond);
	Check(chrono.Minute == 60 * chrono.Second);
	Check(chrono.Hour == 60 * chrono.Minute);
	Check(sizeof(Duration) == 8);
	Duration day = 24 * chrono.Hour;
	Check(day == 86400000000000LL);
}

// ~~~~ the platform defines the build passes

Test(cframework/types, PlatformDefinesMatchTheMachine) {
	int32 endianDefines = 0;
#if defined(cframework_endian_little)
	endianDefines++;
#endif
#if defined(cframework_endian_big)
	endianDefines++;
#endif
	Check(endianDefines == 1);

	uint32 probe = 0x01020304;
	byteRef first = (byteRef)&probe;
#if defined(cframework_endian_little)
	Check(*first == 0x04);
#else
	Check(*first == 0x01);
#endif

	int32 osDefines = 0;
#if defined(cframework_os_linux)
	osDefines++;
#endif
#if defined(cframework_os_windows)
	osDefines++;
#endif
#if defined(cframework_os_darwin)
	osDefines++;
#endif
#if defined(cframework_os_freebsd)
	osDefines++;
#endif
	Check(osDefines == 1);

#if defined(cframework_arch_amd64) || defined(cframework_arch_arm64) || defined(cframework_arch_mips64) || defined(cframework_arch_ppc64le) || \
	defined(cframework_arch_riscv64) || defined(cframework_arch_s390x) || defined(cframework_arch_loong64)
	Check(sizeof(pointer) == 8);
#elif defined(cframework_arch_386) || defined(cframework_arch_arm) || defined(cframework_arch_mips) || defined(cframework_arch_mipsle) || \
	defined(cframework_arch_ppc)
	Check(sizeof(pointer) == 4);
#else
	Check(!"no known cframework_arch_* define");
#endif
}

// ~~~~ references

Test(cframework/types, ReferencesReadAndWrite) {
	int32 value = 1;
	int32Ref writable = &value;
	*writable = 5;
	int32RefMC readOnly = writable;	 // a writable reference passes to a read-only one without conversion
	Check(*readOnly == 5);
	int32RefCM fixed = &value;
	*fixed = 7;
	Check(value == 7);
}

// ~~~~ arrays

Test(cframework/types, NewArrayOfCoversTheWholeStorage) {
	byte storage[1500];
	byteArray buffer = NewArrayOf(byte, storage);
	Check(buffer.Data == storage);
	Check(buffer.Length == 1500);

	uint32 ports[8];
	uint32Array all = NewArrayOf(uint32, ports);
	Check(all.Length == 8);
}

// ~~~~ strings

Test(cframework/types, ALiteralKnowsItsLength) {
	string name = NewStringOf("remote");
	Check(name.Length == 6);
	Check(NewStringOf("").Length == 0);
	Check(NewStringOf("a\0b").Length == 3);	 // a zero byte is just a byte
	Check(S("remote").Length == 6 && strings.Equal(S("remote"), NewStringOf("remote")));	 // the short form
}

Test(cframework/types, StringEqualComparesBytes) {
	Check(strings.Equal(NewStringOf("remote"), NewStringOf("remote")));
	Check(!strings.Equal(NewStringOf("remote"), NewStringOf("remotes")));
	Check(!strings.Equal(NewStringOf("remote"), NewStringOf("Remote")));
	Check(strings.Equal(NewStringOf(""), (string){nil, 0}));
	Check(!strings.Equal(NewStringOf("a\0b"), NewStringOf("a\0c")));
}

Test(cframework/types, StringPartIsAView) {
	string url = NewStringOf("https://relay.example.com:5959");
	string host = part(url, 8, 25);
	Check(strings.Equal(host, NewStringOf("relay.example.com")));
	Check(host.Data == url.Data + 8);
	CheckPanics("range 8 to 99 out of range, length 30", (void)part(url, 8, 99));
}

Test(cframework/types, BuiltInsReadStrings) {
	string port = NewStringOf("5959");
	Check(len(port) == 4 && at(port, 0) == '5' && at(port, 3) == '9');
	Check(len(part(port, 1, 1)) == 0);
	CheckPanics("index 4 out of range, length 4", (void)at(port, 4));
}

// ~~~~ errors

DefineError(errExample, "example");

static error Fails(bool fail) { return fail ? errExample : nil; }

Test(cframework/types, ErrorsAreUniqueValuesWithText) {
	Check(Fails(false) == nil);
	error err = Fails(true);
	Check(err == errExample);
	Check(err != errors.Timeout);
	Check(strings.Equal(err->Text, NewStringOf("example")));
	Check(strings.Equal(errors.Timeout->Text, NewStringOf("timeout")));
}

// ~~~~ checks and panics

static int32 ensureCalls = 0;
static bool CountedTrue(void) {
	ensureCalls++;
	return true;
}

Test(cframework/types, EnsurePanicsWithTheCondition) {
	CheckPanics("1 + 1 == 3", Ensure(1 + 1 == 3));
	Ensure(1 + 1 == 2);
	Check(true);
}

Test(cframework/types, EnsureIsCompiledOutInTheFastModes) {
	ensureCalls = 0;
	Ensure(CountedTrue());
#if cframeworkChecks
	Check(ensureCalls == 1);
#else
	Check(ensureCalls == 0);
#endif
}

Test(cframework/types, PanicCarriesItsMessage) { CheckPanics("unreachable state", Panic("unreachable state")); }

static_assert(sizeof(int32) == 4);  // at file scope

Test(cframework/types, StaticAssertWorksInFunctions) {
	static_assert(sizeof(int64) == 8);
	Check(true);
}

// ~~~~ scoped cleanup

static int32 cleanupLog[8];
static int32 cleanupCount = 0;

static void DeleteCounter(int32RefRef counter) {
	if (*counter != nil) {
		cleanupLog[cleanupCount] = **counter;
		cleanupCount++;
		*counter = nil;
	}
}

static int32 one = 1;
static int32 two = 2;
static int32 three = 3;

static void TwoCounters(void) {
	Deferred(DeleteCounter) int32Ref first = &one;
	Deferred(DeleteCounter) int32Ref second = &two;
	(void)first;
	(void)second;
}

static int32Ref TakeCounter(void) {
	Deferred(DeleteCounter) int32Ref counter = &three;
	return Take(&counter);
}

static bool EarlyReturn(bool leave) {
	Deferred(DeleteCounter) int32Ref counter = &one;
	if (leave) {
		return true;
	}
	(void)counter;
	return false;
}

Test(cframework/types, DeferredRunsInReverseOrder) {
	cleanupCount = 0;
	TwoCounters();
	Check(cleanupCount == 2);
	Check(cleanupLog[0] == 2 && cleanupLog[1] == 1);
}

Test(cframework/types, DeferredRunsOnEveryExit) {
	cleanupCount = 0;
	EarlyReturn(true);
	EarlyReturn(false);
	Check(cleanupCount == 2);
}

Test(cframework/types, TakeHandsTheValueOut) {
	cleanupCount = 0;
	int32Ref taken = TakeCounter();
	Check(taken == &three);
	Check(cleanupCount == 0);  // the cleanup found nil

	byte storage[2] = {};
	byteArray buffer = NewArrayOf(byte, storage);
	byteArray moved = Take(&buffer);  // works on arrays too: the variable becomes empty
	Check(moved.Length == 2 && buffer.Length == 0 && buffer.Data == nil);
}

Test(cframework/types, BytesAndTextAreViewsOfEachOther) {
	byte storage[] = {'p', 'o', 'r', 't'};
	byteArray bytes = NewArrayOf(byte, storage);
	string text = StringOfBytes(bytes);
	Check(strings.Equal(text, NewStringOf("port")));
	Check((void const*)text.Data == (void const*)storage);  // the same bytes, not a copy
	byteArrayMC back = BytesOfString(text);
	Check(back.Data == storage && back.Length == 4);
	Check(StringOfBytes(back).Length == 4);	 // read-only bytes work too
}

static bool Same(string actual, char const* expected) { return strings.Equal(actual, (string){expected, strlen(expected)}); }

Test(cframework/types, StringsAreSearchedAndCutWithoutCopies) {
	string text = NewStringOf("  key = value  \n");
	Check(strings.HasPrefix(text, NewStringOf("  key")));
	Check(!strings.HasPrefix(NewStringOf("ke"), NewStringOf("key")));
	Check(strings.HasSuffix(text, NewStringOf("  \n")));
	Check(strings.HasPrefix(text, NewStringOf("")) && strings.HasSuffix(text, NewStringOf("")));
	string trimmed = strings.TrimSpace(text);
	Check(Same(trimmed, "key = value"));
	Check(trimmed.Data == text.Data + 2);  // a view, not a copy
	Check(strings.TrimSpace(NewStringOf(" \t\r\n")).Length == 0);
	Check(strings.Index(trimmed, NewStringOf("=")) == 4);
	Check(strings.Index(trimmed, NewStringOf("value")) == 6);
	Check(strings.Index(trimmed, NewStringOf("values")) == -1);
	Check(strings.Index(trimmed, NewStringOf("")) == 0);
	Check(strings.Contains(trimmed, NewStringOf("y = v")));
	Check(!strings.Contains(NewStringOf(""), NewStringOf("a")));
}

Test(cframework/types, StringCutSplitsAroundTheFirstSeparator) {
	string key;
	string value;
	Check(strings.Cut(NewStringOf("mtu=1400=x"), '=', &key, &value));
	Check(Same(key, "mtu") && Same(value, "1400=x"));
	Check(!strings.Cut(NewStringOf("no separator"), '=', &key, &value));
	Check(Same(key, "no separator") && value.Length == 0);
	Check(!strings.Cut(NewStringOf(""), '=', &key, &value));
	Check(key.Length == 0 && value.Length == 0);

	string rest = NewStringOf("one\ntwo\n\nfour");
	char const* expected[] = {"one", "two", "", "four"};
	usize count = 0;
	usize wrong = 0;
	string line;
	bool more = true;
	while (more) {
		more = strings.Cut(rest, '\n', &line, &rest);
		wrong += count < 4 ? !Same(line, expected[count]) : 1;
		count++;
	}
	Check(count == 4 && wrong == 0);
}

// C23 refuses a struct defined in an `auto` variable's initializer, so the built-ins' compile-time checks define none
Test(cframework/types, AutoTakesTheBuiltIns) {
	byte storage[4] = {};
	auto name = NewStringOf("remote");
	auto bytes = NewArrayOf(byte, storage);
	auto view = BytesOf(name);
	Check(name.Length == 6 && bytes.Length == 4 && view.Length == 6);
}

Test(cframework/types, ListsAndArraysHaveReferenceTypes) {
	uint32 storage[2] = {7, 8};
	uint32Array array = NewArrayOf(uint32, storage);
	uint32ArrayRef reference = &array;
	Check(reference->Length == 2);
	byteList bytes = {};
	byteListRef list = &bytes;
	stringListRef names = nil;
	Check(list->Length == 0 && names == nil);
}
