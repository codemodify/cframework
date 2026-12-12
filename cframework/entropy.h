#ifndef cframework_entropy_h
#define cframework_entropy_h

//
// cframework/entropy: random numbers from the OS, fit for keys and nonces.
// design.md section 12 ("Random numbers"); under-the-hood.md section 17.
//
//		byte nonce[12];
//		entropy.Fill(NewArrayOf(byte, nonce));
//		Duration jitter = (Duration)entropy.Below(500) * chrono.Millisecond;	// 0 to 499 ms, each as likely
//
// Nothing here fails: if the OS has no random bytes to give, the process panics. At boot the first call waits until
// the kernel has gathered enough noise, rather than give bytes an attacker could guess.
//

#include <cframework/types>

void cframework_entropy_Fill(byteArray into);	// every byte of it
uint64 cframework_entropy_Uint64(void);

// 0 ≤ value < limit, each as likely as the others; `limit` is not 0
uint64 cframework_entropy_Below(uint64 limit);

// ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~
// The package: cframework_entropy_<Name> above is called or read as entropy.<Name>. The table is constant, so an
// optimised build calls the functions directly and folds the constants.

typedef struct {
	typeof(cframework_entropy_Fill)* Fill;
	typeof(cframework_entropy_Uint64)* Uint64;
	typeof(cframework_entropy_Below)* Below;
} cframeworkEntropyPackage;

[[maybe_unused]] static cframeworkEntropyPackage const entropy = {
	.Fill = cframework_entropy_Fill,
	.Uint64 = cframework_entropy_Uint64,
	.Below = cframework_entropy_Below,
};

#endif
