#include <cframework/testing>

#include <cframework/entropy>
#include <cframework/memory>

Test(cframework/entropy, FillFillsEveryByte) {
	byte first[64] = {};
	byte second[64] = {};
	entropy.Fill(NewArrayOf(byte, first));
	entropy.Fill(NewArrayOf(byte, second));
	usize zeros = 0;
	for (usize i = 0; i < sizeof(first); i++) {
		zeros += first[i] == 0;
	}
	Check(zeros < 8);  // 64 bytes, each 0 one time in 256
	Check(memcmp(first, second, sizeof(first)) != 0);
	entropy.Fill((byteArray){nil, 0});	// nothing to fill
}

// more than one call to the OS gives: getrandom hands out at most 32 MB at once, less when interrupted
Test(cframework/entropy, ALargeFillComesWhole) {
	byteArray large = byteArrayNew(memory.System(), 1 << 20);
	Check(large.Length == 1 << 20);
	entropy.Fill(large);
	usize zerosAtTheEnd = 0;
	for (usize i = large.Length - 4096; i < large.Length; i++) {
		zerosAtTheEnd += at(large, i) == 0;
	}
	Check(zerosAtTheEnd < 64);	// about 16 expected
	byteArrayDelete(memory.System(), &large);
}

Test(cframework/entropy, NumbersDiffer) {
	uint64 seen[16];
	for (usize i = 0; i < 16; i++) {
		seen[i] = entropy.Uint64();
		for (usize j = 0; j < i; j++) {
			Check(seen[i] != seen[j]);
		}
	}
}

Test(cframework/entropy, BelowStaysBelowAndSpreadsEvenly) {
	Check(entropy.Below(1) == 0);
	usize counts[4] = {};
	for (usize i = 0; i < 4000; i++) {
		uint64 value = entropy.Below(4);
		Check(value < 4);
		counts[value < 4 ? value : 0]++;
	}
	for (usize i = 0; i < 4; i++) {
		Check(counts[i] > 850 && counts[i] < 1150);	 // 1000 expected; outside is 1 in a million or less
	}
	uint64 huge = (uint64)1 << 63 | 1;	// the worst limit: almost half the draws are drawn again
	for (usize i = 0; i < 100; i++) {
		Check(entropy.Below(huge) < huge);
	}
}

Test(cframework/entropy, BelowZeroIsAMistake) { CheckPanics("limit > 0", (void)entropy.Below(0)); }
