#include <cframework/strconv>
#include <cframework/strings>

// Text that is not the expected form is strconv.ErrSyntax; a number that does not fit is strconv.ErrRange. On an
// error the value is left as it was.

cframeworkDefinePackageError(strconv, ErrSyntax, "not the expected form");
cframeworkDefinePackageError(strconv, ErrRange, "out of range");

static bool parseIsDigit(char character) { return character >= '0' && character <= '9'; }

error cframework_strconv_ParseUint(string text, uint64Ref value) {
	Ensure(value != nil);
	if (text.Length == 0) {
		return strconv.ErrSyntax;
	}
	uint64 result = 0;
	for (usize i = 0; i < text.Length; i++) {
		if (!parseIsDigit(text.Data[i])) {
			return strconv.ErrSyntax;
		}
		uint64 digit = (uint64)(text.Data[i] - '0');
		if (result > (uint64Max - digit) / 10) {
			return strconv.ErrRange;
		}
		result = result * 10 + digit;
	}
	*value = result;
	return nil;
}

error cframework_strconv_ParseInt(string text, int64Ref value) {
	Ensure(value != nil);
	bool negative = text.Length > 0 && text.Data[0] == '-';
	bool hasSign = text.Length > 0 && (text.Data[0] == '-' || text.Data[0] == '+');
	uint64 magnitude;
	error err = strconv.ParseUint(hasSign ? part(text, 1, text.Length) : text, &magnitude);
	if (err != nil) {
		return err;
	}
	if (negative) {
		if (magnitude > (uint64)int64Max + 1) {
			return strconv.ErrRange;
		}
		*value = magnitude == (uint64)int64Max + 1 ? int64Min : -(int64)magnitude;
	} else {
		if (magnitude > (uint64)int64Max) {
			return strconv.ErrRange;
		}
		*value = (int64)magnitude;
	}
	return nil;
}

error cframework_strconv_ParseBool(string text, boolRef value) {
	Ensure(value != nil);
	if (strings.Equal(text, NewStringOf("true"))) {
		*value = true;
		return nil;
	}
	if (strings.Equal(text, NewStringOf("false"))) {
		*value = false;
		return nil;
	}
	return strconv.ErrSyntax;
}
