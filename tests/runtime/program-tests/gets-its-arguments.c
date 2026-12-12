// arguments: relay.example.com 5959 "two words"
// expect exit: 0
#include <cframework/os>
#include <cframework/runtime>
#include <cframework/strings>

error Main() {
	stringArrayMC arguments = os.Args();
	if (arguments.Length != 4) {
		return errors.NotSupported;
	}
	if (!strings.Equal(at(arguments, 1), NewStringOf("relay.example.com")) || !strings.Equal(at(arguments, 2), NewStringOf("5959")) ||
		!strings.Equal(at(arguments, 3), NewStringOf("two words"))) {
		return errors.System;
	}
	return nil;
}
