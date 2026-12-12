#ifndef cframework_strings_h
#define cframework_strings_h

//
// cframework/strings: formatting values into text, building text, and C strings for direct calls into C.
// design.md section 6 ("Building text"); under-the-hood.md section 1.
//
//		os.WriteStdout(strings.Format("{} took {}\n", FormatString(name), FormatDuration(took)));	// nothing allocated
//
// `strings.Format` and `strings.AppendFormat` are macros of those names (at the end), which claim the two names as
// the built-ins claim theirs.
//

#include <cframework/memory>
#include <cframework/types>

// ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~
// StringBuilder: a plain value. Appending never fails out loud: when it can't, the builder remembers it and
// later appends do nothing, so it is checked once with StringBuilderFull.

typedef struct {
	usize Capacity;	 // starting room when there is no storage; 0: 64 bytes
	usize GrowBy;	 // 0: double when full; otherwise grow by exactly this many bytes
	usize Limit;	 // 0: no limit; otherwise never grow beyond this many bytes, then report full
} StringBuilderOptions;

typedef struct {
	charList text;
	bool full;
} StringBuilder;
DefineRef(StringBuilder);

StringBuilder cframeworkNewStringBuilder(AllocatorRef allocator, byteArray storage, StringBuilderOptions options, AllocationSiteRefMC site);
void cframeworkStringBuilderAppend(StringBuilderRef builder, string text, AllocationSiteRefMC site);

// strings.NewBuilder, NewBuilderOf and Append are with the formatting calls below

bool cframework_strings_Full(StringBuilderRefMC builder);		// an append did not fit: out of memory, Limit, or storage
string cframework_strings_Text(StringBuilderRefMC builder);		// a view, valid until the builder changes
void cframework_strings_DeleteBuilder(StringBuilderRef builder);			// gives the memory back; usable with Deferred

// ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~
// Formatting: `{}` placeholders in a literal format, and every value wrapped by the function that says its type.
//
//		strings.AppendFormat(&builder, "connect {}:{} failed: {}", FormatString(host), FormatUint(port), FormatError(err));
//
// `{{` and `}}` write literal braces. A lone brace, or a placeholder count that does not match the values, is a
// programmer mistake and panics.

typedef enum : uint8 {
	cframeworkFormatString,
	cframeworkFormatInt,
	cframeworkFormatUint,
	cframeworkFormatHex,
	cframeworkFormatFloat,
	cframeworkFormatBool,
	cframeworkFormatDuration,
	cframeworkFormatError,
	cframeworkFormatBytes,
	cframeworkFormatCustom,  // a wrapper from another block: its own function writes the value
} cframeworkFormatKind;

typedef struct FormatValue FormatValue;
DefineRef(FormatValue);

// how another block's wrapper writes its value, e.g. FormatTime in cframework/chrono
typedef void (*FormatCode)(StringBuilderRef builder, FormatValueRefMC value, AllocationSiteRefMC site);

struct FormatValue {
	cframeworkFormatKind kind;
	int32 digits;		// FormatHex: zero-padded width; FormatFloat: decimals
	FormatCode custom;	// cframeworkFormatCustom
	union {
		string text;
		int64 integer;
		uint64 natural;
		float64 real;
		bool truth;
		error failure;
		byteArrayMC bytes;
		pointer reference;
	} value;
};

void cframeworkStringBuilderFormat(StringBuilderRef builder, string format, FormatValueRefMC values, usize count, string file, int32 line,
								string function, AllocationSiteRefMC site);


// what another block's wrapper returns: its function, and a number or a pointer for that function to use
static inline FormatValue cframeworkFormatWith(FormatCode code, int64 integer, pointer reference) {
	FormatValue value = {cframeworkFormatCustom, 0, code, {.integer = integer}};
	if (reference != nil) {
		value.value.reference = reference;
	}
	return value;
}

static inline FormatValue FormatString(string text) {
	FormatValue value = {cframeworkFormatString, 0, nil, {.text = text}};
	return value;
}

// any signed integer, in decimal
static inline FormatValue FormatInt(int64 number) {
	FormatValue value = {cframeworkFormatInt, 0, nil, {.integer = number}};
	return value;
}

// any unsigned integer, in decimal
static inline FormatValue FormatUint(uint64 number) {
	FormatValue value = {cframeworkFormatUint, 0, nil, {.natural = number}};
	return value;
}

// lowercase hexadecimal, zero-padded to `digits`
static inline FormatValue FormatHex(uint64 number, int32 digits) {
	FormatValue value = {cframeworkFormatHex, digits, nil, {.natural = number}};
	return value;
}

// a fixed number of decimals; the decimal point is always `.`
static inline FormatValue FormatFloat(float64 number, int32 decimals) {
	FormatValue value = {cframeworkFormatFloat, decimals, nil, {.real = number}};
	return value;
}

static inline FormatValue FormatBool(bool truth) {
	FormatValue value = {cframeworkFormatBool, 0, nil, {.truth = truth}};
	return value;
}

// as Go writes durations: 1.5s, 250ms, 2h3m0s, 1.5µs
static inline FormatValue FormatDuration(Duration duration) {
	FormatValue value = {cframeworkFormatDuration, 0, nil, {.integer = duration}};
	return value;
}

// the error's text, or "nil"
static inline FormatValue FormatError(error failure) {
	FormatValue value = {cframeworkFormatError, 0, nil, {.failure = failure}};
	return value;
}

static inline FormatValue cframeworkFormatBytesOf(byteArrayMC bytes) {
	FormatValue value = {cframeworkFormatBytes, 0, nil, {.bytes = bytes}};
	return value;
}

// the bytes in hexadecimal, separated by spaces: "0a 1b ff"; takes writable and read-only arrays
#define FormatBytes(array) cframeworkFormatBytesOf(BytesOf(array))

// ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~
// C strings, for the rare direct call into a C API: `Data` ends in \0, which `Length` does not count

// strings.NewCString(allocator, text): a terminated copy, Data nil when out of memory; strings.DeleteCString gives
// back what it allocated, terminator included (in the package below)
charArray cframeworkNewCString(AllocatorRef allocator, string text, AllocationSiteRefMC site);
void cframeworkDeleteCString(AllocatorRef allocator, charArrayRef text, AllocationSiteRefMC site);

// ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~
// Formatting, and building text, through the package
//
//		string line = strings.Format("{} took {}", FormatString(name), FormatDuration(took));
//
//		StringBuilder report = strings.NewBuilder(allocator, (StringBuilderOptions){});
//		strings.AppendFormat(&report, "{} took {}\n", FormatString(name), FormatDuration(took));
//		strings.DeleteBuilder(&report);
//
// strings.Format gives the text in 1 KB of the caller's block, nothing allocated: it lasts until that block ends
// (strings.Clone keeps it longer), and a longer text is cut there, since its length can come from input. A text of
// any length goes into a builder with strings.AppendFormat.
//
// Both take the format and its values as Go's Sprintf does, and pass Formatted(...) on: only a macro can count the
// values, take the format as a literal and say which line of the program it is on. logs.Write takes Formatted(...).

typedef struct {
	string format;
	FormatValueRefMC values;
	usize count;
	string file;  // where Formatted(...) was written, for a panic's message
	int32 line;
	string function;
} FormattedText;

// the values with one empty one after them, so a format without values is fine too; the count leaves it out
#define Formatted(format, ...)                                                                                  \
	((FormattedText){NewStringOf(format), (FormatValue[]){__VA_ARGS__ __VA_OPT__(, ) {}},                       \
					 sizeof((FormatValue[]){__VA_ARGS__ __VA_OPT__(, ) {}}) / sizeof(FormatValue) - 1, cframeworkHere})

StringBuilder cframework_strings_NewBuilder(AllocatorRef allocator, StringBuilderOptions options);	// grows from the allocator

// starts in existing storage; moves to the allocator when the text no longer fits, or, with a nil allocator, stops
// there and reports full
StringBuilder cframework_strings_NewBuilderOf(byteArray storage, AllocatorRef allocator, StringBuilderOptions options);
void cframework_strings_Append(StringBuilderRef builder, string text);
void cframework_strings_AppendFormat(StringBuilderRef builder, FormattedText text);
string cframework_strings_Format(byteArray room, FormattedText text);	// the text in `room`, cut where it ends
string cframework_strings_Clone(AllocatorRef allocator, string text);	   // a copy; shorter than text when out of memory
charArray cframework_strings_NewCString(AllocatorRef allocator, string text);	   // a terminated copy; Data nil when out of memory
void cframework_strings_DeleteCString(AllocatorRef allocator, charArrayRef text);  // gives back what NewCString allocated

// gives back a string's bytes, allocated by whatever made it (strings.Clone, os.Getwd, a captured output),
// and empties it
static inline void cframework_strings_Delete(AllocatorRef allocator, stringRef text) {
	cframeworkFree(allocator, (pointer)text->Data, text->Length, 1, 1, cframeworkPackageSite("strings.Delete"));
	*text = (string){};
}

// ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~
// The package: cframework_strings_<Name> above is called or read as strings.<Name>. The table is constant, so an
// optimised build calls the functions directly and folds the constants.

typedef struct {
	typeof(cframework_strings_Equal)* Equal;
	typeof(cframework_strings_HasPrefix)* HasPrefix;
	typeof(cframework_strings_HasSuffix)* HasSuffix;
	typeof(cframework_strings_TrimSpace)* TrimSpace;
	typeof(cframework_strings_Index)* Index;
	typeof(cframework_strings_Contains)* Contains;
	typeof(cframework_strings_Cut)* Cut;
	typeof(cframework_strings_Full)* Full;
	typeof(cframework_strings_Text)* Text;
	typeof(cframework_strings_DeleteBuilder)* DeleteBuilder;
	typeof(cframework_strings_NewBuilder)* NewBuilder;
	typeof(cframework_strings_NewBuilderOf)* NewBuilderOf;
	typeof(cframework_strings_Append)* Append;
	typeof(cframework_strings_Format)* Format;
	typeof(cframework_strings_AppendFormat)* AppendFormat;
	typeof(cframework_strings_Clone)* Clone;
	typeof(cframework_strings_NewCString)* NewCString;
	typeof(cframework_strings_DeleteCString)* DeleteCString;
	typeof(cframework_strings_Delete)* Delete;
} cframeworkStringsPackage;

[[maybe_unused]] static cframeworkStringsPackage const strings = {
	.Equal = cframework_strings_Equal,
	.HasPrefix = cframework_strings_HasPrefix,
	.HasSuffix = cframework_strings_HasSuffix,
	.TrimSpace = cframework_strings_TrimSpace,
	.Index = cframework_strings_Index,
	.Contains = cframework_strings_Contains,
	.Cut = cframework_strings_Cut,
	.Full = cframework_strings_Full,
	.Text = cframework_strings_Text,
	.DeleteBuilder = cframework_strings_DeleteBuilder,
	.NewBuilder = cframework_strings_NewBuilder,
	.NewBuilderOf = cframework_strings_NewBuilderOf,
	.Append = cframework_strings_Append,
	.Format = cframework_strings_Format,
	.AppendFormat = cframework_strings_AppendFormat,
	.Clone = cframework_strings_Clone,
	.NewCString = cframework_strings_NewCString,
	.DeleteCString = cframework_strings_DeleteCString,
	.Delete = cframework_strings_Delete,
};

// strings.Format("…", values…) and strings.AppendFormat(&builder, "…", values…). A macro's name is not expanded
// again inside it, so each calls the table's field of the same name, with the room or the builder and Formatted(…).
#define cframeworkFormatRoom 1024
#define Format(...) Format(NewArrayOf(byte, (byte[cframeworkFormatRoom]){}), Formatted(__VA_ARGS__))
#define AppendFormat(builder, ...) AppendFormat(builder, Formatted(__VA_ARGS__))

#endif
