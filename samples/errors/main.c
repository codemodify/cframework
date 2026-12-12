//
// errors: errors are values, compared with ==; a program's own are declared once; cleanups run at every return.
//
//		brick build && output/linux-amd64-debug/errors
//

#include <cframework/os>
#include <cframework/runtime>
#include <cframework/strconv>
#include <cframework/strings>

// a program's own errors: one constant record each, so == tells them apart
DefineError(errEmptyName, "the name is empty");
DefineError(errLongName, "the name is longer than 12 bytes");

static error CheckName(string name) {
	if (len(name) == 0) {
		return errEmptyName;
	}
	return len(name) > 12 ? errLongName : nil;
}

// Deferred gives the builder back at every return, the early one included
static error Describe(AllocatorRef allocator, string name) {
	Deferred(strings, DeleteBuilder) StringBuilder text = strings.NewBuilder(allocator, (StringBuilderOptions){});
	error err = CheckName(name);
	if (err != nil) {
		return err;
	}
	strings.AppendFormat(&text, "\"{}\" has {} letters", FormatString(name), FormatUint(len(name)));
	os.WriteStdout(strings.Format("{}\n", FormatString(strings.Text(&text))));
	return nil;
}

error Main() {
	AllocatorRef allocator = runtime.Allocator();
	string names[] = {NewStringOf("cframework"), NewStringOf(""), NewStringOf("a name far too long")};
	for (usize i = 0; i < sizeof(names) / sizeof(names[0]); i++) {
		error err = Describe(allocator, names[i]);
		if (err == errEmptyName) {
			os.WriteStdout(strings.Format("an empty name: skipped\n"));
		} else if (err != nil) {
			os.WriteStdout(strings.Format("\"{}\": {}\n", FormatString(names[i]), FormatError(err)));  // the error's own text
		}
	}

	// the blocks' errors are values in their packages, or in `errors` when several share them
	byteArray contents = {};
	error err = os.ReadFile(allocator, NewStringOf("no-such-settings.conf"), &contents);
	if (err == errors.NotFound) {
		os.WriteStdout(strings.Format("no settings file: the defaults stand\n"));
	}
	uint64 port = 0;
	err = strconv.ParseUint(NewStringOf("59x9"), &port);
	os.WriteStdout(strings.Format("\"59x9\" as a number: {} (strconv.ErrSyntax: {})\n", FormatError(err), FormatBool(err == strconv.ErrSyntax)));

	// a programmer's mistake is not an error but a panic, in every build that has checks: Debug and ReleaseSafe
	Ensure(len(names[0]) == 10);
	return nil;	 // an error returned here is printed, and the exit status is 1
}
