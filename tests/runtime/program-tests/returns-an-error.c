// expect exit: 1
// expect stderr: error: timeout
#include <cframework/runtime>

error Main() {
	return errors.Timeout;
}
