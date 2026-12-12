// numbers wider than a byte have no one byte order: they are encoded before they are hashed
#include <cframework/hash/blake3>
Hash Example(void);
Hash Example(void) {
	uint32 numbers[2] = {1, 2};
	byte bytes[2] = {1, 2};
#ifndef cframework_negative_control
	(void)bytes;
	return blake3.Of(BytesOf(NewArrayOf(uint32, numbers)));
#else
	(void)numbers;
	return blake3.Of(BytesOf(NewArrayOf(byte, bytes)));
#endif
}
