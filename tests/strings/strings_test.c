#include <cframework/testing>

#include <cframework/chrono>
#include <cframework/memory>
#include <cframework/strconv>
#include <cframework/strings>

// The `strings` package (a trial of Go-style names): the same calls as the rest of the block, through its table.

static AllocatorRef Memory(void) { return memory.System(); }

Test(cframework/strings, StringsBuildAndFormat) {
	StringBuilder line = strings.NewBuilder(Memory(), (StringBuilderOptions){});
	strings.Append(&line, NewStringOf("ping "));
	strings.AppendFormat(&line, "{} took {}", FormatString(NewStringOf("relay")), FormatDuration(1500 * chrono.Millisecond));
	Check(!strings.Full(&line));
	Check(strings.Equal(strings.Text(&line), NewStringOf("ping relay took 1.5s")));
	strings.DeleteBuilder(&line);
}

Test(cframework/strings, StringsBuildInStorage) {
	byte storage[8];
	StringBuilder line = strings.NewBuilderOf(NewArrayOf(byte, storage), nil, (StringBuilderOptions){});
	strings.AppendFormat(&line, "{}{}", FormatInt(1234), FormatInt(5678));
	Check(!strings.Full(&line) && strings.Equal(strings.Text(&line), NewStringOf("12345678")));
	strings.Append(&line, NewStringOf("9"));  // no room, no allocator: full
	Check(strings.Full(&line));
	strings.DeleteBuilder(&line);
}

Test(cframework/strings, StringsLookAtText) {
	string text = NewStringOf("  key value  ");
	string trimmed = strings.TrimSpace(text);
	Check(strings.Equal(trimmed, NewStringOf("key value")));
	Check(strings.HasPrefix(trimmed, NewStringOf("key")) && strings.HasSuffix(trimmed, NewStringOf("value")));
	Check(strings.Contains(trimmed, NewStringOf("y v")) && strings.Index(trimmed, NewStringOf("value")) == 4);
	string key;
	string value;
	Check(strings.Cut(trimmed, ' ', &key, &value));
	Check(strings.Equal(key, NewStringOf("key")) && strings.Equal(value, NewStringOf("value")));
}

Test(cframework/strings, StringsParse) {
	int64 number = 0;
	Check(strconv.ParseInt(NewStringOf("-42"), &number) == nil && number == -42);
	Check(strconv.ParseInt(NewStringOf("4x"), &number) == strconv.ErrSyntax && number == -42);
	Duration duration = 0;
	Check(chrono.ParseDuration(NewStringOf("1m30s"), &duration) == nil && duration == 90 * chrono.Second);
	bool truth = false;
	Check(strconv.ParseBool(NewStringOf("true"), &truth) == nil && truth);
}

Test(cframework/strings, StringsClone) {
	string original = NewStringOf("some text");
	string copy = strings.Clone(Memory(), original);
	Check(copy.Length == original.Length && copy.Data != original.Data && strings.Equal(copy, original));
	strings.Delete(Memory(), &copy);	 // the memory check fails the test if it is not given back
	Check(copy.Data == nil && copy.Length == 0);
	string empty = strings.Clone(Memory(), NewStringOf(""));
	Check(empty.Length == 0);
	strings.Delete(Memory(), &empty);
}

Test(cframework/strings, StringsCString) {
	charArray text = strings.NewCString(Memory(), NewStringOf("abc"));
	Check(text.Length == 3 && text.Data[3] == 0);
	strings.DeleteCString(Memory(), &text);
	Check(text.Data == nil);
}

Test(cframework/strings, StringsFormatChecksTheCount) {
	StringBuilder line = strings.NewBuilder(Memory(), (StringBuilderOptions){});
	CheckPanics("a format with 2 {} got 1 values", strings.AppendFormat(&line, "{} and {}", FormatInt(1)));
	strings.DeleteBuilder(&line);
}
