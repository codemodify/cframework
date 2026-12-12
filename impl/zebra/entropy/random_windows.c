#define WIN32_LEAN_AND_MEAN

#include <cframework/entropy>

#if defined(cframework_os_windows)

#include <windows.h>
#include <bcrypt.h>

void cframework_entropy_Fill(byteArray into) {
	usize done = 0;
	while (done < into.Length) {
		usize part = into.Length - done < 0x40000000 ? into.Length - done : 0x40000000;	// a ULONG's worth at most
		if (!BCRYPT_SUCCESS(BCryptGenRandom(nil, into.Data + done, (ULONG)part, BCRYPT_USE_SYSTEM_PREFERRED_RNG))) {
			Panic("the OS gave no random bytes");
		}
		done += part;
	}
}

#endif
