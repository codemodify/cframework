//
// Step 4 of 10: errors.
//
// C reports failure in many ways: -1 and errno, NULL, false, a status code. cframework has one: a function that can
// fail returns an `error`, and its results come back through pointers. nil means it worked.
//
// An error is a pointer to a constant record that holds its text, so == tells errors apart, as in Go:
//
//		if (err == strconv.ErrSyntax) ...
//
// cframework's calls cannot be ignored by accident: dropping the error one returns does not compile, except
// os.WriteStdout's and os.WriteStderr's. (void)! drops one on purpose. An error returned from Main is printed, and
// the exit status is 1.
//
//		brick build && output/linux-amd64-debug/04-errors
//		output/linux-amd64-debug/04-errors 250; echo "exit status $?"
//

#include <cframework/os>
#include <cframework/runtime>
#include <cframework/strconv>
#include <cframework/strings>

// the program's own error: defined once, compared with ==
DefineError(errTooMuch, "a percentage is at most 100");

// a percentage from text: the error says what was wrong, and the number comes back through `percent`
static error ParsePercent(string text, uint64Ref percent) {
	error err = strconv.ParseUint(text, percent);
	if (err != nil) {
		return err;	 // strconv.ErrSyntax or strconv.ErrRange, passed on as they are
	}
	if (*percent > 100) {
		return errTooMuch;
	}
	return nil;
}

error Main() {
	stringArrayMC arguments = os.Args();
	if (len(arguments) > 1) {
		uint64 percent = 0;
		error err = ParsePercent(at(arguments, 1), &percent);
		if (err == nil) {
			os.WriteStdout(strings.Format("{}%\n", FormatUint(percent)));
		}
		return err;	 // nil: exit status 0; an error: "error: <its text>", and exit status 1
	}

	string inputs[] = {NewStringOf("42"), NewStringOf("250"), NewStringOf("4x2")};
	for (usize i = 0; i < sizeof(inputs) / sizeof(inputs[0]); i++) {
		uint64 percent = 0;
		error err = ParsePercent(inputs[i], &percent);
		if (err == nil) {
			os.WriteStdout(strings.Format("{}: {}%\n", FormatString(inputs[i]), FormatUint(percent)));
		} else if (err == errTooMuch) {
			os.WriteStdout(strings.Format("{}: too much\n", FormatString(inputs[i])));
		} else {
			os.WriteStdout(strings.Format("{}: {}\n", FormatString(inputs[i]), FormatError(err)));	// the error's own text
		}
	}
	return nil;
}
