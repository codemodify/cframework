#ifndef cframework_testing_h
#define cframework_testing_h

//
// cframework/testing: unit tests. Registers tests, counts checks, and catches panics so a test can expect one.
// design.md section 13 ("Tests"). `brick test` builds every `*_test.c` file with it.
//
//		Test(session, RetriesAreCounted) {
//			SessionRef session = NewSession(...);
//			Check(session->Retries == 0);
//			CheckPanics("index 5 out of range", (void)at(bytes, 5));
//		}
//
// It stands in for the runtime: it has the program's `main`, which runs every test, and the panic functions; a
// panic that no test expects still ends the process, with the message the runtime would print.
//

#include <cframework/types>

#include <setjmp.h>

// CheckPanics runs a statement after setjmp; GCC warns that values made by the statement could be lost by
// longjmp. The panic branch never reads them, so the warning does not apply to tests.
#if defined(__GNUC__) && !defined(__clang__)
#pragma GCC diagnostic ignored "-Wclobbered"
#endif

typedef void (*TestCode)(void);

void cframeworkTestRegister(char const* group, char const* name, TestCode code);
void cframeworkTestCheck(bool passed, char const* expression, char const* file, int line);
void cframeworkTestExpectPanic(jmp_buf* target);
void cframeworkTestPanicSeen(char const* expected, char const* statement, char const* file, int line);
void cframeworkTestPanicMissing(char const* statement, char const* file, int line);

// the text of the last caught panic, e.g. "index 5 out of range, length 3"
char const* cframework_testing_LastPanic(void);

// a folder of this test run's own, in the system's temporary folder (TMPDIR, TEMP or TMP): made on first use,
// removed with everything in it when the tests end. With `/` between names, on every OS.
string cframework_testing_TempDir(void);

// a test in a group; the groups are reported in the order their first test runs. The test's function is
// `test<name>`, so a test may be named after what it tests (FormatHex, Clone).
#define Test(group, name)                                                                              \
	static void cframeworkConcat(test, name)(void);                                                    \
	__attribute__((constructor)) static void cframeworkConcat(registerTest, name)(void) {              \
		cframeworkTestRegister(#group, #name, cframeworkConcat(test, name));                           \
	}                                                                                                  \
	static void cframeworkConcat(test, name)(void)

#define Check(condition) cframeworkTestCheck((condition) ? true : false, #condition, __FILE__, __LINE__)

// runs `statement` and checks that it panics with a message containing `expected`;
// in ReleaseFast and ReleaseSmall the checks are compiled out, so nothing is run. `cframework_test_without_panics`
// does the same for ThreadSanitizer runs: on current toolchains (GCC 16, clang 23, glibc 2.44) it cannot follow the
// longjmp that catches a panic. The other runs cover the panics; that run is for races.
#if cframeworkChecks && !defined(cframework_test_without_panics)
#define CheckPanics(expected, statement)                                     \
	do {                                                                     \
		jmp_buf cframeworkTestTarget;                                               \
		if (setjmp(cframeworkTestTarget) == 0) {                                    \
			cframeworkTestExpectPanic(&cframeworkTestTarget);                              \
			statement;                                                       \
			cframeworkTestPanicMissing(#statement, __FILE__, __LINE__);             \
		} else {                                                             \
			cframeworkTestPanicSeen((expected), #statement, __FILE__, __LINE__);    \
		}                                                                    \
	} while (0)
#else
#define CheckPanics(expected, statement) \
	do {                                 \
		if (0) {                         \
			statement;                   \
		}                                \
	} while (0)
#endif

// ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~
// The package: cframework_testing_<Name> above is called or read as testing.<Name>. The table is constant, so an
// optimised build calls the functions directly and folds the constants.

typedef struct {
	typeof(cframework_testing_LastPanic)* LastPanic;
	typeof(cframework_testing_TempDir)* TempDir;
} cframeworkTestingPackage;

[[maybe_unused]] static cframeworkTestingPackage const testing = {
	.LastPanic = cframework_testing_LastPanic,
	.TempDir = cframework_testing_TempDir,
};

#endif
