#include <cframework/chrono>
#include <cframework/strings>

#include <stdio.h>	// snprintf: floats, and panic messages

// The format is checked before anything is written: a lone brace, or a count of `{}` that does not match the
// values, panics without leaving half a message in the builder. Integers and durations are cframework's own code;
// floats use the C library, whose decimal point is `.` because cframework never changes the locale.

static void formatAppend(StringBuilderRef builder, char const* text, usize length, AllocationSiteRefMC site) {
	cframeworkStringBuilderAppend(builder, (string){text, length}, site);
}

// digits of `value` written backwards, ending at `at`; returns where they start
static usize formatDigits(char* buffer, usize at, uint64 value, uint64 base) {
	static char const digits[] = "0123456789abcdef";
	do {
		at--;
		buffer[at] = digits[value % base];
		value /= base;
	} while (value != 0);
	return at;
}

static void formatInteger(StringBuilderRef builder, int64 number, AllocationSiteRefMC site) {
	char buffer[24];
	uint64 magnitude = number < 0 ? (uint64)0 - (uint64)number : (uint64)number;  // works for int64Min too
	usize at = formatDigits(buffer, sizeof(buffer), magnitude, 10);
	if (number < 0) {
		at--;
		buffer[at] = '-';
	}
	formatAppend(builder, buffer + at, sizeof(buffer) - at, site);
}

static void formatUnsigned(StringBuilderRef builder, uint64 number, AllocationSiteRefMC site) {
	char buffer[24];
	usize at = formatDigits(buffer, sizeof(buffer), number, 10);
	formatAppend(builder, buffer + at, sizeof(buffer) - at, site);
}

static void formatHex(StringBuilderRef builder, uint64 number, int32 digits, AllocationSiteRefMC site) {
	char buffer[80];
	usize at = formatDigits(buffer, sizeof(buffer), number, 16);
	if (digits > 64) {
		digits = 64;
	}
	while (digits > 0 && sizeof(buffer) - at < (usize)digits) {
		at--;
		buffer[at] = '0';
	}
	formatAppend(builder, buffer + at, sizeof(buffer) - at, site);
}

static void formatFloat(StringBuilderRef builder, float64 number, int32 decimals, AllocationSiteRefMC site) {
	char buffer[512];  // the widest float64 in %f is 309 digits, plus up to 100 decimals
	if (decimals < 0) {
		decimals = 0;
	}
	if (decimals > 100) {
		decimals = 100;
	}
	int length = snprintf(buffer, sizeof(buffer), "%.*f", (int)decimals, number);
	if (length < 0) {
		return;
	}
	formatAppend(builder, buffer, (usize)length < sizeof(buffer) ? (usize)length : sizeof(buffer) - 1, site);
}

// ~~~~ durations, exactly as Go's time.Duration.String

// the fraction of value / 10^precision, without trailing zeros, ending at `at`; leaves the whole part in *value
static usize formatFraction(char* buffer, usize at, uint64Ref value, int32 precision) {
	bool printing = false;
	for (int32 i = 0; i < precision; i++) {
		uint64 digit = *value % 10;
		printing = printing || digit != 0;
		if (printing) {
			at--;
			buffer[at] = (char)('0' + digit);
		}
		*value /= 10;
	}
	if (printing) {
		at--;
		buffer[at] = '.';
	}
	return at;
}

static void formatDuration(StringBuilderRef builder, Duration duration, AllocationSiteRefMC site) {
	char buffer[32];  // the longest is -2562047h47m16.854775808s
	usize at = sizeof(buffer);
	uint64 left = duration < 0 ? (uint64)0 - (uint64)duration : (uint64)duration;
	if (left == 0) {
		formatAppend(builder, "0s", 2, site);
		return;
	}
	at--;
	buffer[at] = 's';
	if (left < (uint64)chrono.Second) {
		int32 precision;
		if (left < (uint64)chrono.Microsecond) {
			precision = 0;
			at--;
			buffer[at] = 'n';
		} else if (left < (uint64)chrono.Millisecond) {
			precision = 3;
			at -= 2;
			buffer[at] = (char)0xC2;  // µ, U+00B5, in UTF-8
			buffer[at + 1] = (char)0xB5;
		} else {
			precision = 6;
			at--;
			buffer[at] = 'm';
		}
		at = formatFraction(buffer, at, &left, precision);
		at = formatDigits(buffer, at, left, 10);
	} else {
		at = formatFraction(buffer, at, &left, 9);
		at = formatDigits(buffer, at, left % 60, 10);	 // seconds
		left /= 60;
		if (left > 0) {
			at--;
			buffer[at] = 'm';
			at = formatDigits(buffer, at, left % 60, 10);  // minutes
			left /= 60;
			if (left > 0) {
				at--;
				buffer[at] = 'h';
				at = formatDigits(buffer, at, left, 10);	// hours
			}
		}
	}
	if (duration < 0) {
		at--;
		buffer[at] = '-';
	}
	formatAppend(builder, buffer + at, sizeof(buffer) - at, site);
}

static void formatBytes(StringBuilderRef builder, byteArrayMC bytes, AllocationSiteRefMC site) {
	static char const digits[] = "0123456789abcdef";
	char buffer[3 * 64];
	usize used = 0;
	for (usize i = 0; i < bytes.Length; i++) {
		if (i > 0) {
			buffer[used] = ' ';
			used++;
		}
		buffer[used] = digits[bytes.Data[i] >> 4];
		buffer[used + 1] = digits[bytes.Data[i] & 0x0F];
		used += 2;
		if (used > sizeof(buffer) - 3) {
			formatAppend(builder, buffer, used, site);
			used = 0;
		}
	}
	formatAppend(builder, buffer, used, site);
}

static void formatValue(StringBuilderRef builder, FormatValue value, AllocationSiteRefMC site) {
	switch (value.kind) {
		case cframeworkFormatString:
			cframeworkStringBuilderAppend(builder, value.value.text, site);
			break;
		case cframeworkFormatInt:
			formatInteger(builder, value.value.integer, site);
			break;
		case cframeworkFormatUint:
			formatUnsigned(builder, value.value.natural, site);
			break;
		case cframeworkFormatHex:
			formatHex(builder, value.value.natural, value.digits, site);
			break;
		case cframeworkFormatFloat:
			formatFloat(builder, value.value.real, value.digits, site);
			break;
		case cframeworkFormatBool:
			cframeworkStringBuilderAppend(builder, value.value.truth ? NewStringOf("true") : NewStringOf("false"), site);
			break;
		case cframeworkFormatDuration:
			formatDuration(builder, value.value.integer, site);
			break;
		case cframeworkFormatError:
			cframeworkStringBuilderAppend(builder, value.value.failure != nil ? value.value.failure->Text : NewStringOf("nil"), site);
			break;
		case cframeworkFormatBytes:
			formatBytes(builder, value.value.bytes, site);
			break;
		case cframeworkFormatCustom:
			Ensure(value.custom != nil);
			value.custom(builder, &value, site);
			break;
	}
}

// ~~~~

[[noreturn]] static void formatPanic(char const* message, string file, int32 line, string function) {
	cframeworkPanic((string){message, strlen(message)}, file, line, function);
}

static usize formatPlaceholders(string format, string file, int32 line, string function) {
	usize count = 0;
	for (usize i = 0; i < format.Length; i++) {
		char current = format.Data[i];
		bool hasNext = i + 1 < format.Length;
		if (current == '{') {
			if (hasNext && format.Data[i + 1] == '{') {
				i++;
			} else if (hasNext && format.Data[i + 1] == '}') {
				count++;
				i++;
			} else {
				formatPanic("a lone { in a format: write {} for a value, {{ for a brace", file, line, function);
			}
		} else if (current == '}') {
			if (hasNext && format.Data[i + 1] == '}') {
				i++;
			} else {
				formatPanic("a lone } in a format: write }} for a brace", file, line, function);
			}
		}
	}
	return count;
}

void cframeworkStringBuilderFormat(StringBuilderRef builder, string format, FormatValueRefMC values, usize count, string file, int32 line,
								string function, AllocationSiteRefMC site) {
	Ensure(builder != nil);
	usize placeholders = formatPlaceholders(format, file, line, function);
	if (placeholders != count) {
		char message[96];
		snprintf(message, sizeof(message), "a format with %zu {} got %zu values", placeholders, count);
		formatPanic(message, file, line, function);
	}

	usize start = 0;
	usize next = 0;
	for (usize i = 0; i < format.Length; i++) {
		char current = format.Data[i];
		if (current != '{' && current != '}') {
			continue;
		}
		formatAppend(builder, format.Data + start, i - start, site);
		if (format.Data[i + 1] == current) {
			formatAppend(builder, format.Data + i, 1, site);  // {{ or }}
		} else {
			formatValue(builder, values[next], site);	// {}
			next++;
		}
		i++;
		start = i + 1;
	}
	formatAppend(builder, format.Data + start, format.Length - start, site);
}
