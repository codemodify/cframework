#include <cframework/runtime>

#include <stdio.h>
#include <stdlib.h>	 // abort

// Writes "panic: <what>" and "  <file>:<line> in <function>" to stderr, then aborts. No allocation and no
// formatting library: a panic must work when memory has run out.

static void panicWrite(string text) { fwrite(text.Data, 1, text.Length, stderr); }

static void panicWriteNumber(uint64 number) {
	char digits[20];
	usize count = 0;
	do {
		digits[sizeof(digits) - 1 - count] = (char)('0' + number % 10);
		number /= 10;
		count++;
	} while (number != 0);
	fwrite(digits + sizeof(digits) - count, 1, count, stderr);
}

static void panicStart(void) {
	fflush(stdout);	 // what the program printed before comes first
	panicWrite(NewStringOf("panic: "));
}

[[noreturn]] static void panicEnd(string file, int32 line, string function) {
	panicWrite(NewStringOf("\n  "));
	panicWrite(file);
	panicWrite(NewStringOf(":"));
	panicWriteNumber((uint64)line);
	panicWrite(NewStringOf(" in "));
	panicWrite(function);
	panicWrite(NewStringOf("\n"));
	fflush(stderr);
	abort();
}

void cframeworkPanic(string message, string file, int32 line, string function) {
	panicStart();
	panicWrite(message);
	panicEnd(file, line, function);
}

void cframeworkPanicEnsure(string condition, string file, int32 line, string function) {
	panicStart();
	panicWrite(condition);
	panicEnd(file, line, function);
}

void cframeworkPanicIndex(usize index, usize length, string file, int32 line, string function) {
	panicStart();
	panicWrite(NewStringOf("index "));
	panicWriteNumber(index);
	panicWrite(NewStringOf(" out of range, length "));
	panicWriteNumber(length);
	panicEnd(file, line, function);
}

void cframeworkPanicRange(usize from, usize to, usize length, string file, int32 line, string function) {
	panicStart();
	panicWrite(NewStringOf("range "));
	panicWriteNumber(from);
	panicWrite(NewStringOf(" to "));
	panicWriteNumber(to);
	panicWrite(NewStringOf(" out of range, length "));
	panicWriteNumber(length);
	panicEnd(file, line, function);
}
