#include <cframework/testing>

#include <cframework/strconv>
#include <cframework/strings>

static bool UintIs(string text, uint64 expected) {
	uint64 value = 0;
	return strconv.ParseUint(text, &value) == nil && value == expected;
}

static bool IntIs(string text, int64 expected) {
	int64 value = 0;
	return strconv.ParseInt(text, &value) == nil && value == expected;
}

static error UintFails(string text) {
	uint64 value = 7;
	error err = strconv.ParseUint(text, &value);
	return value == 7 ? err : nil;	// a failure leaves the value alone
}

static error IntFails(string text) {
	int64 value = 7;
	error err = strconv.ParseInt(text, &value);
	return value == 7 ? err : nil;
}

Test(cframework/strconv, ParseUintReadsDecimal) {
	Check(UintIs(NewStringOf("0"), 0));
	Check(UintIs(NewStringOf("5959"), 5959));
	Check(UintIs(NewStringOf("007"), 7));
	Check(UintIs(NewStringOf("18446744073709551615"), uint64Max));
	Check(UintFails(NewStringOf("18446744073709551616")) == strconv.ErrRange);
	Check(UintFails(NewStringOf("")) == strconv.ErrSyntax);
	Check(UintFails(NewStringOf("-1")) == strconv.ErrSyntax);
	Check(UintFails(NewStringOf("+1")) == strconv.ErrSyntax);
	Check(UintFails(NewStringOf("12a")) == strconv.ErrSyntax);
	Check(UintFails(NewStringOf(" 1")) == strconv.ErrSyntax);
}

Test(cframework/strconv, ParseIntReadsSignedDecimal) {
	Check(IntIs(NewStringOf("-42"), -42));
	Check(IntIs(NewStringOf("+42"), 42));
	Check(IntIs(NewStringOf("9223372036854775807"), int64Max));
	Check(IntIs(NewStringOf("-9223372036854775808"), int64Min));
	Check(IntFails(NewStringOf("9223372036854775808")) == strconv.ErrRange);
	Check(IntFails(NewStringOf("-9223372036854775809")) == strconv.ErrRange);
	Check(IntFails(NewStringOf("-")) == strconv.ErrSyntax);
	Check(IntFails(NewStringOf("--1")) == strconv.ErrSyntax);
}

Test(cframework/strconv, ParseBoolReadsTrueAndFalse) {
	bool value = false;
	Check(strconv.ParseBool(NewStringOf("true"), &value) == nil && value);
	Check(strconv.ParseBool(NewStringOf("false"), &value) == nil && !value);
	Check(strconv.ParseBool(NewStringOf("yes"), &value) == strconv.ErrSyntax);
	Check(strconv.ParseBool(NewStringOf("TRUE"), &value) == strconv.ErrSyntax);
}
