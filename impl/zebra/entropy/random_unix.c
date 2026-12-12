// getrandom (glibc hides <sys/random.h>'s declarations in strict C); asked for before any system header
#define _GNU_SOURCE
#if defined(__APPLE__)
#define _DARWIN_C_SOURCE  // arc4random_buf
#endif

#include <cframework/entropy>

#if defined(cframework_os_unix)

#include <stdlib.h>	 // arc4random_buf on macOS and the BSDs

#if defined(cframework_os_linux)

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <sys/random.h>
#include <unistd.h>

// Linux before 3.17 has no getrandom: /dev/urandom instead, once /dev/random is readable, which is how those
// kernels say their pool has been seeded; /dev/urandom alone would give bytes from an empty pool at boot.
static bool fromDevice(byteArray into) {
	static bool seeded;	 // set once; a race only means a second, harmless wait
	if (!seeded) {
		int waiting = open("/dev/random", O_RDONLY | O_CLOEXEC);
		if (waiting < 0) {
			return false;
		}
		struct pollfd ready = {.fd = waiting, .events = POLLIN};
		while (poll(&ready, 1, -1) < 0 && errno == EINTR) {
		}
		close(waiting);
		seeded = true;
	}
	int device = open("/dev/urandom", O_RDONLY | O_CLOEXEC);
	if (device < 0) {
		return false;
	}
	usize done = 0;
	while (done < into.Length) {
		isize got = read(device, into.Data + done, into.Length - done);
		if (got < 0 && errno == EINTR) {
			continue;
		}
		if (got <= 0) {
			close(device);
			return false;
		}
		done += (usize)got;
	}
	close(device);
	return true;
}

void cframework_entropy_Fill(byteArray into) {
	usize done = 0;
#if !defined(cframework_test_fallbacks)
	while (done < into.Length) {
		// waits until the pool is seeded, then never again; large requests come back in parts
		isize got = getrandom(into.Data + done, into.Length - done, 0);
		if (got < 0 && errno == EINTR) {
			continue;
		}
		if (got < 0) {
			break;	// ENOSYS: a kernel before 3.17; anything else, the device
		}
		done += (usize)got;
	}
#endif
	if (done < into.Length && !fromDevice((byteArray){into.Data + done, into.Length - done})) {
		Panic("the OS gave no random bytes");
	}
}

#else

// macOS and the BSDs: never fails, never blocks once the system is up
void cframework_entropy_Fill(byteArray into) {
	if (into.Length > 0) {
		arc4random_buf(into.Data, into.Length);
	}
}

#endif

#endif
