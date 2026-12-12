#include <cframework/testing>

#if !defined(cframework_bootstrap)	 // brick's bootstrap compiles every implementation file: it has no tests

#include <cframework/os>
#include <cframework/exec>  // EnvironmentValue
#include <cframework/chrono>
#include <cframework/runtime>

#include <stdio.h>
#include <stdlib.h>

enum { harnessMaxTests = 1024, harnessPanicTextSize = 512 };

typedef struct {
	char const* block;
	char const* name;
	TestCode code;
} RegisteredTest;

static RegisteredTest tests[harnessMaxTests];
static int testCount = 0;
static int checks = 0;
static int failures = 0;
static char const* currentTest = "";

// per thread: a test catches only its own thread's panics; a panic on another thread ends the process, as in a
// real program
static __thread jmp_buf* panicTarget = 0;
static char panicText[harnessPanicTextSize];

void cframeworkTestRegister(char const* block, char const* name, TestCode code) {
	if (testCount == harnessMaxTests) {
		fprintf(stderr, "harness: more than %d tests\n", harnessMaxTests);
		exit(2);
	}
	tests[testCount].block = block;
	tests[testCount].name = name;
	tests[testCount].code = code;
	testCount++;
}

void cframeworkTestCheck(bool passed, char const* expression, char const* file, int line) {
	checks++;
	if (!passed) {
		failures++;
		printf("    FAIL %s:%d: %s\n", file, line, expression);
	}
}

char const* cframework_testing_LastPanic(void) { return panicText; }

void cframeworkTestExpectPanic(jmp_buf* target) {
	panicText[0] = 0;
	panicTarget = target;
}

void cframeworkTestPanicMissing(char const* statement, char const* file, int line) {
	panicTarget = 0;
	checks++;
	failures++;
	printf("    FAIL %s:%d: expected a panic from: %s\n", file, line, statement);
}

void cframeworkTestPanicSeen(char const* expected, char const* statement, char const* file, int line) {
	checks++;
	if (strstr(panicText, expected) == 0) {
		failures++;
		printf("    FAIL %s:%d: %s panicked with \"%s\", expected \"%s\"\n", file, line, statement, panicText, expected);
	}
}

// ~~~~ the runtime's panic functions, as the unit tests see them

// a panic a test expects goes back to the test; any other ends the run
static void harnessCaught(void) {
	if (panicTarget != 0) {
		jmp_buf* target = panicTarget;
		panicTarget = 0;
		longjmp(*target, 1);
	}
}

static void harnessPanic(string file, int32 line, string function) {
	harnessCaught();
	fprintf(stderr, "panic: %s\n  %.*s:%d in %.*s\n  (during test %s)\n", panicText, (int)file.Length, file.Data, (int)line,
			(int)function.Length, function.Data, currentTest);
	exit(3);
}

void cframeworkPanic(string message, string file, int32 line, string function) {
	snprintf(panicText, sizeof(panicText), "%.*s", (int)message.Length, message.Data);
	harnessPanic(file, line, function);
	abort();
}

void cframeworkPanicEnsure(string condition, string file, int32 line, string function) {
	snprintf(panicText, sizeof(panicText), "%.*s", (int)condition.Length, condition.Data);
	harnessPanic(file, line, function);
	abort();
}

void cframeworkPanicIndex(usize index, usize length, string file, int32 line, string function) {
	snprintf(panicText, sizeof(panicText), "index %llu out of range, length %llu", (unsigned long long)index, (unsigned long long)length);
	harnessPanic(file, line, function);
	abort();
}

void cframeworkPanicRange(usize from, usize to, usize length, string file, int32 line, string function) {
	snprintf(panicText, sizeof(panicText), "range %llu to %llu out of range, length %llu", (unsigned long long)from,
			 (unsigned long long)to, (unsigned long long)length);
	harnessPanic(file, line, function);
	abort();
}

// ~~~~ the common errors: the runtime defines them in programs; tests have this block instead of the runtime

cframeworkCommonErrors(cframeworkDefineCommonError)

static char testFolder[1024];
static usize testFolderLength;

string cframework_testing_TempDir(void) {
	if (testFolderLength == 0) {
		string base = NewStringOf("/tmp");
		char const* names[] = {"TMPDIR", "TEMP", "TMP"};
		string value;
		for (usize i = 0; i < 3; i++) {
			if (os.LookupEnv((string){names[i], strlen(names[i])}, &value) && value.Length > 0) {
				base = value;
				break;
			}
		}
		int length = snprintf(testFolder, sizeof(testFolder), "%.*s/cframework-test-%lld", (int)base.Length, base.Data,
							  (long long)(chrono.WallNow().nanoseconds / 1000));
		testFolderLength = length > 0 && (usize)length < sizeof(testFolder) ? (usize)length : 0;
		for (usize i = 0; i < testFolderLength; i++) {
			if (testFolder[i] == '\\') {
				testFolder[i] = '/';
			}
		}
		if (testFolderLength == 0 || os.MkdirAll((string){testFolder, testFolderLength}, (FileOptions){}) != nil) {
			fprintf(stderr, "testing: could not make a folder for the tests in %.*s\n", (int)base.Length, base.Data);
			exit(2);
		}
	}
	return (string){testFolder, testFolderLength};
}

// the runtime's, stood in for: tests make memory checks of their own, so the program's allocator is the system's
static stringArrayMC programArguments;

AllocatorRef cframework_runtime_Allocator(void) { return memory.System(); }

stringArrayMC cframeworkProgramArguments(void) { return programArguments; }

int main(int count, char** values) {
	stringArray arguments = stringArrayNew(memory.System(), (usize)count);
	for (usize i = 0; i < arguments.Length; i++) {
		at(arguments, i) = (string){values[i], strlen(values[i])};
	}
	programArguments = stringArrayView(arguments);
	char const* block = "";
	for (int i = 0; i < testCount; i++) {
		if (strcmp(block, tests[i].block) != 0) {
			block = tests[i].block;
			printf("%s\n", block);
		}
		int failuresBefore = failures;
		currentTest = tests[i].name;
		tests[i].code();
		printf("  %s %s\n", failures == failuresBefore ? "ok  " : "FAIL", tests[i].name);
	}
	if (testFolderLength > 0 && os.RemoveAll((string){testFolder, testFolderLength}) != nil) {
		printf("could not remove %.*s\n", (int)testFolderLength, testFolder);
	}
	printf("%d tests, %d checks, %d failed\n", testCount, checks, failures);
	programArguments = (stringArrayMC){};
	stringArrayDelete(memory.System(), &arguments);
	return failures == 0 ? 0 : 1;
}

#endif
