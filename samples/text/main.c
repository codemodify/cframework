//
// text: building text, formatting values by type, reading text without copies, and parsing it.
//
//		brick build && output/linux-amd64-debug/text
//

#include <cframework/chrono>
#include <cframework/os>
#include <cframework/runtime>
#include <cframework/strconv>
#include <cframework/strings>

error Main() {
	AllocatorRef allocator = runtime.Allocator();
	// building: a StringBuilder grows from the allocator; every value is wrapped by what says its type
	Deferred(strings, DeleteBuilder) StringBuilder text = strings.NewBuilder(allocator, (StringBuilderOptions){});
	strings.AppendFormat(&text, "{} {} {} {} {}", FormatInt(-42), FormatUint(7), FormatHex(0xBEEF, 8), FormatFloat(3.14159, 2),
									FormatBool(true));
	strings.Append(&text, NewStringOf(" and more"));
	if (strings.Full(&text)) {
		return errors.OutOfMemory;	// checked once, at the end
	}
	os.WriteStdout(strings.Format("built: {}\n", FormatString(strings.Text(&text))));
	os.WriteStdout(strings.Format("a duration {}, bytes [{}], an error \"{}\", braces {{}}\n", FormatDuration(90 * chrono.Second + 250 * chrono.Millisecond),
				  FormatBytes(NewStringOf("hi!")), FormatError(errors.Timeout)));

	// reading: every result is a view into the text it came from
	auto line = strings.TrimSpace(NewStringOf("   host = relay.example.com   "));
	string key;
	string value;
	if (strings.Cut(line, '=', &key, &value)) {
		os.WriteStdout(strings.Format("key \"{}\", value \"{}\"\n", FormatString(strings.TrimSpace(key)), FormatString(strings.TrimSpace(value))));
	}
	auto url = NewStringOf("https://relay.example.com:5959/ws");
	isize port = strings.Index(url, NewStringOf(":5959"));
	os.WriteStdout(strings.Format("secure: {}; a websocket: {}; the host: {}\n", FormatBool(strings.HasPrefix(url, NewStringOf("https://"))),
				  FormatBool(strings.HasSuffix(url, NewStringOf("/ws"))), FormatString(part(url, 8, (usize)port))));

	// parsing: every result checked, mistakes are errors, never guesses
	int64 offset = 0;
	uint64 mtu = 0;
	bool on = false;
	error err = strconv.ParseInt(NewStringOf("-17"), &offset);
	err = err != nil ? err : strconv.ParseUint(NewStringOf("1400"), &mtu);
	err = err != nil ? err : strconv.ParseBool(NewStringOf("true"), &on);
	if (err != nil) {
		return err;
	}
	uint64 huge = 0;
	error tooBig = strconv.ParseUint(NewStringOf("99999999999999999999"), &huge);
	os.WriteStdout(strings.Format("parsed {}, {} and {}; 99999999999999999999 is {}\n", FormatInt(offset), FormatUint(mtu), FormatBool(on),
				  FormatError(tooBig)));

	// a C string, for the rare direct call into a C library: terminated, and given back with its terminator
	charArray copy = strings.NewCString(allocator, NewStringOf("cframework"));
	if (copy.Data == nil) {
		return errors.OutOfMemory;
	}
	os.WriteStdout(strings.Format("a C string of {} bytes, ending in a zero byte: {}\n", FormatUint(len(copy)), FormatBool(copy.Data[copy.Length] == 0)));
	strings.DeleteCString(allocator, &copy);
	return nil;
}
