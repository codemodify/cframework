//
// Step 3 of 10: strings, and the command line.
//
// A C string is a char* that ends at a zero byte: strlen walks along to find it, and a piece of a string has to be
// copied out to get a zero of its own. A cframework `string` is a pointer and a length, {Data, Length}:
//
//		the length is there, nothing is counted;
//		a part of a string is another string over the same bytes, nothing is copied;
//		it is read-only, and it does not own its bytes: here they belong to a literal, or to the command line.
//
// Two strings are compared with strings.Equal, which compares their bytes, as strcmp(a, b) == 0 does.
//
// The command line comes from os.Args(): an array of strings with the program's own name first (argv and
// argc in one). at(arguments, i) is string i, and len(arguments) how many there are; an i past the end stops the
// program with a message, instead of reading whatever memory comes next.
//
//		brick build && output/linux-amd64-debug/03-strings
//		output/linux-amd64-debug/03-strings --verbose relay.example.com
//

#include <cframework/os>
#include <cframework/runtime>
#include <cframework/strings>

error Main() {
	stringArrayMC arguments = os.Args();
	string line = NewStringOf("  host = relay.example.com  ");
	string trimmed = strings.TrimSpace(line);  // the same bytes, a shorter view
	os.WriteStdout(strings.Format("{} bytes, {} once trimmed\n", FormatUint(len(line)), FormatUint(len(trimmed))));

	string key = {};
	string value = {};
	if (strings.Cut(trimmed, '=', &key, &value)) {	// what comes before the first '=', and after it
		key = strings.TrimSpace(key);
		value = strings.TrimSpace(value);
		os.WriteStdout(strings.Format("key \"{}\", value \"{}\"\n", FormatString(key), FormatString(value)));
	}
	os.WriteStdout(strings.Format("the key is host: {}\n", FormatBool(strings.Equal(key, NewStringOf("host")))));
	os.WriteStdout(strings.Format("the host ends in .com: {}\n", FormatBool(strings.HasSuffix(value, NewStringOf(".com")))));
	os.WriteStdout(strings.Format("its first 5 bytes: {}\n", FormatString(part(value, 0, 5))));  // bytes 0 to 4

	// the program's own name is arguments 0; what was typed after it follows
	for (usize i = 1; i < len(arguments); i++) {
		string argument = at(arguments, i);
		string kind = strings.HasPrefix(argument, NewStringOf("-")) ? NewStringOf("an option") : NewStringOf("a word");
		os.WriteStdout(strings.Format("argument {}: {}, {}\n", FormatUint(i), FormatString(argument), FormatString(kind)));
	}
	return nil;
}
