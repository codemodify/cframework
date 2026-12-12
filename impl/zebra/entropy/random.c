#include <cframework/entropy>

// The portable part: numbers made from the platform's bytes (random_unix.c, random_windows.c).

uint64 cframework_entropy_Uint64(void) {
	uint64 value;
	cframework_entropy_Fill((byteArray){(byte*)&value, sizeof(value)});
	return value;
}

// 2^64 is not a multiple of most limits, so a plain `% limit` would make the low results likelier. The values
// below 2^64 mod limit are the extra ones; they are drawn again, which happens less than half the time even for the
// worst limit.
uint64 cframework_entropy_Below(uint64 limit) {
	Ensure(limit > 0);
	uint64 extra = (0 - limit) % limit;	 // 2^64 mod limit, in 64-bit arithmetic
	for (;;) {
		uint64 value = cframework_entropy_Uint64();
		if (value >= extra) {
			return value % limit;
		}
	}
}
