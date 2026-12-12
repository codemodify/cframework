//
// random: numbers from the OS, fit for keys and nonces; nothing to seed, nothing to check.
//
//		brick build && output/linux-amd64-debug/random
//

#include <cframework/chrono>
#include <cframework/entropy>
#include <cframework/os>
#include <cframework/runtime>
#include <cframework/strings>

error Main() {
	byte key[16];
	entropy.Fill(NewArrayOf(byte, key));
	os.WriteStdout(strings.Format("a key: [{}]\n", FormatBytes(NewArrayOf(byte, key))));
	os.WriteStdout(strings.Format("an id: {}\n", FormatHex(entropy.Uint64(), 16)));

	// Below is even: every result as likely as the others
	byte rolls[10];
	for (usize i = 0; i < sizeof(rolls); i++) {
		rolls[i] = (byte)(1 + entropy.Below(6));
	}
	os.WriteStdout(strings.Format("ten dice: [{}]\n", FormatBytes(NewArrayOf(byte, rolls))));
	os.WriteStdout(strings.Format("a retry after {}\n", FormatDuration(chrono.Second + (Duration)entropy.Below(1000) * chrono.Millisecond)));
	return nil;
}
