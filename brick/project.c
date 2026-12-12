#include "brick.h"

DefineError(errProjectInvalid, "the project file is not right");

// A line is a key, spaces, and its value; `#` starts a comment line. What is wrong is said with the file and the
// line, and with the keys that are allowed, as the command line does.
error ReadSettings(AllocatorRef allocator, string path, string allowed, SettingListRef settings) {
	*settings = SettingListNew(allocator, (ListOptions){});
	byteArray contents;
	error err = os.ReadFile(allocator, path, &contents);
	if (err == errors.NotFound) {
		return nil;
	}
	if (err != nil) {
		return err;
	}
	string rest = StringOfBytes(contents);	// the settings point into it: it stays with the allocator
	string line;
	usize number = 0;
	for (bool more = true; more;) {
		more = strings.Cut(rest, '\n', &line, &rest);
		number++;
		line = strings.TrimSpace(line);
		if (line.Length == 0 || line.Data[0] == '#') {
			continue;
		}
		string value = line;
		string key = NextWord(&value);
		bool known = false;
		string keys = allowed;
		while (keys.Length > 0 && !known) {
			known = strings.Equal(NextWord(&keys), key);
		}
		if (!known) {
			StringBuilder message = strings.NewBuilder(allocator, (StringBuilderOptions){});
			strings.AppendFormat(&message, "brick: {}:{}: unknown key \"{}\"; the keys are: {}\n", FormatString(path), FormatUint(number),
								FormatString(key), FormatString(allowed));
			Complain(strings.Text(&message));
			return errProjectInvalid;
		}
		if (value.Length == 0) {
			StringBuilder message = strings.NewBuilder(allocator, (StringBuilderOptions){});
			strings.AppendFormat(&message, "brick: {}:{}: \"{}\" needs a value\n", FormatString(path), FormatUint(number), FormatString(key));
			Complain(strings.Text(&message));
			return errProjectInvalid;
		}
		err = append(settings, (Setting){key, value, number});
		if (err != nil) {
			return err;
		}
	}
	return nil;
}
