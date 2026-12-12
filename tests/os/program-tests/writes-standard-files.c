// expect exit: 0
// expect stdout: to standard output
// expect stderr: to standard error
#include <cframework/os>
#include <cframework/runtime>

error Main() {
	error err = os.WriteString(os.Stdout(), NewStringOf("to standard output\n"));
	if (err == nil) {
		err = os.WriteString(os.Stderr(), NewStringOf("to standard error\n"));
	}
	return err;
}
