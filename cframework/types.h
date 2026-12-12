#ifndef cframework_types_h
#define cframework_types_h

//
// cframework/types: the vocabulary every cframework program is written in.
// design.md section 6 says what each name means; under-the-hood.md section 1 says how it is built.
//
// Names starting with `cframework` are cframework's own internals: the macros below expand to them,
// application code never uses them directly.
//

#include <limits.h>   // CHAR_BIT
#include <stddef.h>   // size_t, ptrdiff_t
#include <stdint.h>   // the exact-size integers
#include <string.h>   // memcmp, memmove

// ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~
// Compiler features: the newest form where the compiler has it, a fallback where it does not.
// `cframework_test_fallbacks` forces every fallback, so the tests cover both paths.

#define cframeworkConcatInner(a, b) a##b
#define cframeworkConcat(a, b)		 cframeworkConcatInner(a, b)

#define cframeworkCold		__attribute__((cold, noinline))
#define cframeworkMustUse	__attribute__((warn_unused_result))

// 0 when `expression` is false; a compile error when it is true: an array of size -1. Not a struct with a
// bit-field of that size, the older trick: C23 refuses a struct defined in an `auto` variable's initializer, and
// `auto name = NewStringOf("...")` must compile.
#define cframeworkZeroOrCompileError(expression) (sizeof(char[1 - 2 * !!(expression)]) - 1)

// 0 for a real array; for a pointer, which would make `sizeof` silently wrong, the build stops and says why. The
// function is never defined: choosing it is the error, and only a pointer chooses it. The 0 stays a constant, so
// NewStringOf("...") and NewArrayOf work in static initializers too.
typeof(sizeof(0)) cframeworkNotAnArray(void)
	__attribute__((error("an array or a string literal is needed here: a pointer does not know its length")));
#define cframeworkMustBeArray(array) \
	__builtin_choose_expr(__builtin_types_compatible_p(typeof(array), typeof(&(array)[0])), cframeworkNotAnArray(), (typeof(sizeof(0)))0)

// Checks (`Ensure`, bounds) are on in Debug and ReleaseSafe, compiled out in ReleaseFast and ReleaseSmall.
#if defined(cframework_mode_release_fast) || defined(cframework_mode_release_small)
#define cframeworkChecks 0
#else
#define cframeworkChecks 1
#endif

// ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~
// Numbers. When the size does not matter use `usize` (or `isize`); when it matters use the exact types.

typedef int8_t int8;
typedef int16_t int16;
typedef int32_t int32;
typedef int64_t int64;

typedef uint8_t uint8;
typedef uint16_t uint16;
typedef uint32_t uint32;
typedef uint64_t uint64;

typedef size_t usize;	   // unsigned, pointer-sized: lengths, sizes, indexes
typedef ptrdiff_t isize;  // signed, pointer-sized: offsets and differences that can be negative

typedef float float32;
typedef double float64;

typedef uint8 byte;
typedef uintptr_t uintptr;  // an integer that can hold a pointer

#define int8Min	 INT8_MIN
#define int8Max	 INT8_MAX
#define int16Min INT16_MIN
#define int16Max INT16_MAX
#define int32Min INT32_MIN
#define int32Max INT32_MAX
#define int64Min INT64_MIN
#define int64Max INT64_MAX

#define uint8Min  0
#define uint8Max  UINT8_MAX
#define uint16Min 0
#define uint16Max UINT16_MAX
#define uint32Min 0
#define uint32Max UINT32_MAX
#define uint64Min 0
#define uint64Max UINT64_MAX

#define usizeMin 0
#define usizeMax SIZE_MAX
#define isizeMin PTRDIFF_MIN
#define isizeMax PTRDIFF_MAX

static_assert(CHAR_BIT == 8);
static_assert(sizeof(float32) == 4 && sizeof(float64) == 8);
static_assert(sizeof(usize) == sizeof(void*) && sizeof(isize) == sizeof(void*));

// ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~
// Time: one unit for every timeout, sleep and timer, as in Go.

typedef int64 Duration;	 // nanoseconds

#define cframework_chrono_Nanosecond	((Duration)1)
#define cframework_chrono_Microsecond ((Duration)1000)
#define cframework_chrono_Millisecond ((Duration)1000000)
#define cframework_chrono_Second		((Duration)1000000000)
#define cframework_chrono_Minute		((Duration)60 * cframework_chrono_Second)
#define cframework_chrono_Hour		((Duration)60 * cframework_chrono_Minute)

// ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~
// Basics

#define nil nullptr	// Go's name for C23's typed null, which no integer can be mistaken for

typedef void* pointer;	// a pointer to anything

// ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~
// References: a pointer to one value. The letters say what can change, first the pointer, then the value
// (M mutable, C constant). `xRef` is `xRefMM`; `xRefRef` is for out-parameters.

#define DefineRef(T)                 \
	typedef T* T##RefMM;             \
	typedef T const* T##RefMC;       \
	typedef T* const T##RefCM;       \
	typedef T const* const T##RefCC; \
	typedef T##RefMM T##Ref;         \
	typedef T##Ref* T##RefRef

// ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~
// Arrays: a C array that knows its length. MM and MC are two struct types (the second letter changes a
// field's type); CM and CC are those types made `const`. `xArray` is `xArrayMM`.
//
// Lists: an array that owns its storage and grows. A list starts with the same `Data` and `Length` as an
// array. `DefineArray(T)` in cframework/memory makes these types and the functions that work on them.

typedef struct Allocator Allocator;	 // defined in cframework/memory
DefineRef(Allocator);

// a list's private part, the same for every list
typedef struct {
	AllocatorRef allocator;	 // nil: never grows beyond the caller's storage
	pointer storage;		 // the caller's storage while `Data` still points into it; never freed
	usize elementSize;
	usize alignment;
	usize growBy;			 // 0: double when full
	usize limit;			 // 0: no limit
	bool full;				 // an append did not fit and could not grow
} cframeworkListState;

// the layout every list shares; cframework's list code reaches a list's fields through it with memcpy
typedef struct {
	pointer Data;
	usize Length;
	usize Capacity;
	cframeworkListState state;
} cframeworkList;

#define cframeworkDefineArrayTypes(T)                                  \
	typedef struct {                                      \
		T* Data;                                          \
		usize Length;                                     \
	} T##ArrayMM;                                         \
	typedef struct {                                      \
		T const* Data;                                    \
		usize Length;                                     \
	} T##ArrayMC;                                         \
	typedef T##ArrayMM const T##ArrayCM;                  \
	typedef T##ArrayMC const T##ArrayCC;                  \
	typedef T##ArrayMM T##Array;                          \
	typedef struct {                                      \
		T* Data;                                          \
		usize Length;                                     \
		usize Capacity;                                   \
		cframeworkListState state;                           \
	} T##List;                                            \
	DefineRef(T##Array);                                  \
	DefineRef(T##List);                                   \
	static_assert(sizeof(T##List) == sizeof(cframeworkList))

// `byte` is `uint8`, so its arrays and lists are the same types as uint8's
#define cframeworkAliasArray(Alias, T)       \
	typedef T##ArrayMM Alias##ArrayMM;       \
	typedef T##ArrayMC Alias##ArrayMC;       \
	typedef T##ArrayCM Alias##ArrayCM;       \
	typedef T##ArrayCC Alias##ArrayCC;       \
	typedef T##Array Alias##Array;           \
	typedef T##List Alias##List;             \
	DefineRef(Alias##Array);                 \
	DefineRef(Alias##List)

DefineRef(int8);
DefineRef(int16);
DefineRef(int32);
DefineRef(int64);
DefineRef(uint8);
DefineRef(uint16);
DefineRef(uint32);
DefineRef(uint64);
DefineRef(usize);
DefineRef(isize);
DefineRef(float32);
DefineRef(float64);
DefineRef(byte);
DefineRef(bool);
DefineRef(pointer);
DefineRef(uintptr);
DefineRef(char);  // cframework's own: `string` is built from it
DefineRef(Duration);

cframeworkDefineArrayTypes(int8);
cframeworkDefineArrayTypes(int16);
cframeworkDefineArrayTypes(int32);
cframeworkDefineArrayTypes(int64);
cframeworkDefineArrayTypes(uint8);
cframeworkDefineArrayTypes(uint16);
cframeworkDefineArrayTypes(uint32);
cframeworkDefineArrayTypes(uint64);
cframeworkDefineArrayTypes(usize);
cframeworkDefineArrayTypes(isize);
cframeworkDefineArrayTypes(float32);
cframeworkDefineArrayTypes(float64);
cframeworkDefineArrayTypes(bool);
cframeworkDefineArrayTypes(pointer);
cframeworkDefineArrayTypes(char);
cframeworkAliasArray(byte, uint8);

// ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~
// Strings: the read-only char array under its own name. A view of UTF-8 bytes that does not own them.

typedef charArrayMC string;
DefineRef(string);
cframeworkDefineArrayTypes(string);

#define cframeworkLiteralLength(literal) (sizeof(literal) - 1 + cframeworkMustBeArray(literal))

// a string from a literal, as Go's "hello" is: a view of the literal's bytes, nothing allocated, never deleted (as
// with NewArrayOf), the length worked out at compile time; a pointer does not compile. strings.Clone makes a copy
// that is allocated.
#define NewStringOf(literal) ((string){(literal), cframeworkLiteralLength(literal)})

// the same, shorter: cframework's one alias, kept on purpose (design.md section 7, "Reading like Go")
#define S(literal) NewStringOf(literal)

// for cframework's own names inside generated functions, always literals: the same string as NewStringOf("..."),
// without its check, which would be compiled again for every function of every type
#define cframeworkNameOf(literal) ((string){(literal), sizeof(literal) - 1})

// the same, as a plain initializer, for objects initialized at compile time (static records, tables)
#define cframeworkStringInitializer(literal) {(literal), cframeworkLiteralLength(literal)}

// ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~
// Errors: a value, as in Go. A pointer to one constant record that carries the error's text; nil is no error.
// A header declares an error with `DeclareError`; exactly one .c file defines it with `DefineError`.

typedef struct {
	string Text;
} ErrorRecord;

// An ignored error is a compile error. Functions carry cframeworkMustUse; clang also takes the mark on the type
// itself, which catches calls through a package's table (strconv.ParseInt), where GCC reads the table's own mark.
#if defined(__clang__)
typedef ErrorRecord const* error __attribute__((warn_unused_result));
#else
typedef ErrorRecord const* error;
#endif
DefineRef(error);

// a program's own errors, named as the program likes: DeclareError(errBuildFailed) in a header, and once, in a .c
// file, DefineError(errBuildFailed, "the build failed")
#define DeclareError(name) extern error const name

#define DefineError(name, text)                                                                       \
	static ErrorRecord const cframeworkConcat(name, Record) = {cframeworkStringInitializer(text)}; \
	error const name = &cframeworkConcat(name, Record)

// a package's errors: the record has a fixed address, which the package's table holds, so it is read as
// os.ErrNotADir and compared with ==
#define cframeworkDeclarePackageError(package, name) extern ErrorRecord const cframework_##package##_##name
#define cframeworkDefinePackageError(package, name, text) \
	ErrorRecord const cframework_##package##_##name = {cframeworkStringInitializer(text)}

// the errors several packages share, in the package `errors`: errors.OutOfMemory, errors.NotFound, ...
cframeworkDeclarePackageError(errors, OutOfMemory);		// an allocator could not provide the memory
cframeworkDeclarePackageError(errors, Timeout);			// a wait ended before the thing it waited for
cframeworkDeclarePackageError(errors, NotSupported);	// this platform cannot do it
cframeworkDeclarePackageError(errors, System);		   // the OS refused, for a reason with no portable name
cframeworkDeclarePackageError(errors, Cancelled);        // the task was cancelled while waiting
cframeworkDeclarePackageError(errors, Usage);            // the command line was wrong, and what was wrong has been printed; exit status 2
cframeworkDeclarePackageError(errors, NotFound);         // no such file, folder, program or name
cframeworkDeclarePackageError(errors, AlreadyExists);    // it is there already
cframeworkDeclarePackageError(errors, PermissionDenied); // the OS does not allow it
cframeworkDeclarePackageError(errors, NoSpace);          // the disk or the quota is full

// their texts, for the one file that defines them: the runtime's, or the test harness's instead
#define cframeworkCommonErrors(define)                  \
	define(OutOfMemory, "out of memory")            \
	define(Timeout, "timeout")                      \
	define(NotSupported, "not supported")           \
	define(System, "system error")                  \
	define(Cancelled, "cancelled")                  \
	define(Usage, "the command line was wrong")     \
	define(NotFound, "not found")                   \
	define(AlreadyExists, "already exists")         \
	define(PermissionDenied, "permission denied")   \
	define(NoSpace, "no space left")

#define cframeworkDefineCommonError(name, text) cframeworkDefinePackageError(errors, name, text);

// ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~
// Checks and panics. Panics are for programmer mistakes, never for input.

// implemented by the runtime; they print what failed and where, then end the process
[[noreturn]] cframeworkCold void cframeworkPanic(string message, string file, int32 line, string function);
[[noreturn]] cframeworkCold void cframeworkPanicEnsure(string condition, string file, int32 line, string function);

// for the built-ins, `at` and `part`: an index or a range outside the elements, at a place in the program
[[noreturn]] cframeworkCold void cframeworkPanicIndex(usize index, usize length, string file, int32 line, string function);
[[noreturn]] cframeworkCold void cframeworkPanicRange(usize from, usize to, usize length, string file, int32 line, string function);

#define cframeworkHere NewStringOf(__FILE__), __LINE__, ((string){__func__, sizeof(__func__) - 1})

#define Panic(message) cframeworkPanic(NewStringOf(message), cframeworkHere)

#if cframeworkChecks
#define Ensure(condition) ((condition) ? (void)0 : cframeworkPanicEnsure(NewStringOf(#condition), cframeworkHere))
#else
#define Ensure(condition) ((void)(false && (condition)))  // never runs, but is still compiled, so its names count as used
#endif

static inline void cframeworkCheckIndex(usize index, usize length, string file, int32 line, string function) {
#if cframeworkChecks
	if (index >= length) {
		cframeworkPanicIndex(index, length, file, line, function);
	}
#else
	(void)index, (void)length, (void)file, (void)line, (void)function;
#endif
}

static inline void cframeworkCheckRange(usize from, usize to, usize length, string file, int32 line, string function) {
#if cframeworkChecks
	if (from > to || to > length) {
		cframeworkPanicRange(from, to, length, file, line, function);
	}
#else
	(void)from, (void)to, (void)length, (void)file, (void)line, (void)function;
#endif
}

// ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~
// Arrays over existing storage. The rest of what works on arrays is generated per type: DefineArray, in
// cframework/memory.

// an array over a plain C array; nothing is allocated, so it is never deleted
#define NewArrayOf(T, storage) ((T##Array){(storage), sizeof(storage) / sizeof((storage)[0]) + cframeworkMustBeArray(storage)})

// ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~
// Built-ins, as Go's: the same words for every array, list and string, whatever its elements. They are macros, not a
// package's functions: a function returns one type, and these give back the type they were given.
//
//		len(s)				  how many elements
//		at(s, index)		  the element, checked; assignable, `at(ports, 0) = 22`, unless `s` is read-only
//		part(s, from, to)	  the elements from `from` up to `to`, of an array or a string: the same type and storage
//		append(&list, v...)	  in cframework/memory
//
// An index or a range outside the elements panics, with the place in the program: `index 5 out of range, length 1`,
// `main.c:12 in Main`. `s` and every argument are worked out once.

#define len(s) ((s).Length)

#define at(s, index)                                                                    \
	(*({                                                                                \
		auto cframeworkAtOf = (s);                                                      \
		usize cframeworkAtIndex = (index);                                              \
		cframeworkCheckIndex(cframeworkAtIndex, cframeworkAtOf.Length, cframeworkHere); \
		cframeworkAtOf.Data + cframeworkAtIndex;                                        \
	}))

// a list's part would be a list with nothing of its own, so it takes the list's elements: part(TListArray(&list), …)
#define part(s, from, to)                                                                                                           \
	({                                                                                                                              \
		auto cframeworkPartOf = (s);                                                                                                \
		static_assert(sizeof(cframeworkPartOf) != sizeof(cframeworkList),                                                           \
					  "part takes an array or a string: for a list, take part of its elements, part(TListArray(&list), from, to)"); \
		usize cframeworkPartFrom = (from);                                                                                          \
		usize cframeworkPartTo = (to);                                                                                              \
		cframeworkCheckRange(cframeworkPartFrom, cframeworkPartTo, cframeworkPartOf.Length, cframeworkHere);                        \
		cframeworkPartOf.Data += cframeworkPartFrom;                                                                                \
		cframeworkPartOf.Length = cframeworkPartTo - cframeworkPartFrom;                                                            \
		cframeworkPartOf;                                                                                                           \
	})

// ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~
// Working with strings without allocating; a string's part is the built-in `part`

// lengths first, then one memcmp
static inline bool cframework_strings_Equal(string a, string b) {
	return a.Length == b.Length && (a.Length == 0 || memcmp(a.Data, b.Data, a.Length) == 0);
}

static inline bool cframework_strings_HasPrefix(string text, string start) {
	return text.Length >= start.Length && (start.Length == 0 || memcmp(text.Data, start.Data, start.Length) == 0);
}

static inline bool cframework_strings_HasSuffix(string text, string end) {
	return text.Length >= end.Length && (end.Length == 0 || memcmp(text.Data + text.Length - end.Length, end.Data, end.Length) == 0);
}

static inline bool cframeworkIsSpace(char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; }

// without the spaces, tabs and line ends at either end
static inline string cframework_strings_TrimSpace(string text) {
	usize from = 0;
	usize to = text.Length;
	while (from < to && cframeworkIsSpace(text.Data[from])) {
		from++;
	}
	while (to > from && cframeworkIsSpace(text.Data[to - 1])) {
		to--;
	}
	string trimmed = {text.Data + from, to - from};
	return trimmed;
}

// where `part` first starts in `text`, or -1; an empty part is at 0
static inline isize cframework_strings_Index(string text, string part) {
	if (part.Length == 0) {
		return 0;
	}
	for (usize at = 0; at + part.Length <= text.Length; at++) {
		if (text.Data[at] == part.Data[0] && memcmp(text.Data + at, part.Data, part.Length) == 0) {
			return (isize)at;
		}
	}
	return -1;
}

static inline bool cframework_strings_Contains(string text, string part) { return cframework_strings_Index(text, part) >= 0; }

// splits `text` around the first `separator`: true, with what comes before and after it; false when it is not
// there, with all of `text` before and nothing after. Reading lines: `while (strings.Cut(rest, '\n', &line, &rest))`
static inline bool cframework_strings_Cut(string text, char separator, stringRef before, stringRef after) {
	char const* found = text.Length > 0 ? (char const*)memchr(text.Data, separator, text.Length) : nil;
	if (found == nil) {
		*before = text;
		string nothing = {text.Data + text.Length, 0};
		*after = nothing;
		return false;
	}
	usize at = (usize)(found - text.Data);
	string head = {text.Data, at};
	string tail = {text.Data + at + 1, text.Length - at - 1};
	*before = head;
	*after = tail;
	return true;
}

// the same bytes seen as text, no copy: a file's contents become parseable. Takes any array or list of bytes;
// nothing checks the bytes are UTF-8.
#define StringOfBytes(bytes)                                                      \
	({                                                                            \
		typeof(bytes) cframeworkBytes = (bytes);                                 \
		(void)(cframeworkBytes.Data == (byte const*)0);                              \
		(string){(char const*)cframeworkBytes.Data, cframeworkBytes.Length};            \
	})

// the same text seen as bytes, no copy, read-only
static inline byteArrayMC BytesOfString(string text) {
	byteArrayMC bytes = {(byte const*)text.Data, text.Length};
	return bytes;
}

// for calls that take bytes or text: any array, list or string of one-byte elements, seen as read-only bytes;
// wider elements do not compile, since they need an encoding first
#define BytesOf(data)                                                                                    \
	({                                                                                                          \
		typeof(data) cframeworkData = (data);                                                                  \
		(byteArrayMC){(byte const*)cframeworkData.Data, cframeworkData.Length + cframeworkZeroOrCompileError(sizeof(*cframeworkData.Data) != 1)}; \
	})

// ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~
// Scoped cleanup

// runs `cleanup(&variable)` at every exit of the variable's scope; the variable must be set where declared
#define Deferred(...) cframeworkDeferredPick(__VA_ARGS__, cframeworkDeferredPackage, cframeworkDeferredPlain)(__VA_ARGS__)
#define cframeworkDeferredPick(first, second, chosen, ...) chosen
#define cframeworkDeferredPlain(function) __attribute__((__cleanup__(function)))
#define cframeworkDeferredPackage(package, function) __attribute__((__cleanup__(cframework_##package##_##function)))

// hands a value out of its scope: returns it and sets the variable to nil (or empty), so a cleanup finds nothing
#define Take(reference)                                                 \
	({                                                                  \
		typeof(*(reference)) cframeworkTaken = *(reference);           \
		*(reference) = (typeof(*(reference))){};                   \
		cframeworkTaken;                                                   \
	})

// ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~
// The package: cframework_errors_<Name> above is called or read as errors.<Name>. The table is constant, so an
// optimised build calls the functions directly and folds the constants.

typedef struct {
	error OutOfMemory;
	error Timeout;
	error NotSupported;
	error System;
	error Cancelled;
	error Usage;
	error NotFound;
	error AlreadyExists;
	error PermissionDenied;
	error NoSpace;
} cframeworkErrorsPackage;

[[maybe_unused]] static cframeworkErrorsPackage const errors = {
	.OutOfMemory = &cframework_errors_OutOfMemory,
	.Timeout = &cframework_errors_Timeout,
	.NotSupported = &cframework_errors_NotSupported,
	.System = &cframework_errors_System,
	.Cancelled = &cframework_errors_Cancelled,
	.Usage = &cframework_errors_Usage,
	.NotFound = &cframework_errors_NotFound,
	.AlreadyExists = &cframework_errors_AlreadyExists,
	.PermissionDenied = &cframework_errors_PermissionDenied,
	.NoSpace = &cframework_errors_NoSpace,
};

#endif
