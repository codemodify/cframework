#include <cframework/chrono>
#include <cframework/strconv>

// Durations follow Go's time.ParseDuration exactly: "1h30m", "250ms", "-1.5s", "0". Text that is not the expected
// form is strconv.ErrSyntax; a duration that does not fit is strconv.ErrRange. On an error the value is left as it was.

static bool parseIsDigit(char character) { return character >= '0' && character <= '9'; }

// a port of Go's time.ParseDuration

static uint64 const parseLimit = (uint64)1 << 63;

// the leading digits as an integer; false on overflow
static bool parseLeadingInteger(string text, usizeRef at, uint64Ref result) {
	uint64 integer = 0;
	for (; *at < text.Length && parseIsDigit(text.Data[*at]); (*at)++) {
		if (integer > parseLimit / 10) {
			return false;
		}
		integer = integer * 10 + (uint64)(text.Data[*at] - '0');
		if (integer > parseLimit) {
			return false;
		}
	}
	*result = integer;
	return true;
}

// the leading digits of a fraction; past the precision it can hold, it only skips digits
static uint64 parseLeadingFraction(string text, usizeRef at, float64Ref scale) {
	uint64 fraction = 0;
	bool overflow = false;
	*scale = 1;
	for (; *at < text.Length && parseIsDigit(text.Data[*at]); (*at)++) {
		if (overflow) {
			continue;
		}
		if (fraction > (parseLimit - 1) / 10) {
			overflow = true;
			continue;
		}
		uint64 next = fraction * 10 + (uint64)(text.Data[*at] - '0');
		if (next > parseLimit) {
			overflow = true;
			continue;
		}
		fraction = next;
		*scale *= 10;
	}
	return fraction;
}

static bool parseUnit(string unit, uint64Ref nanoseconds) {
	static struct {
		string name;
		uint64 nanoseconds;
	} const units[] = {
		{cframeworkStringInitializer("ns"), 1},
		{cframeworkStringInitializer("us"), 1000},
		{cframeworkStringInitializer("\xC2\xB5s"), 1000},	// µs, U+00B5
		{cframeworkStringInitializer("\xCE\xBCs"), 1000},	// μs, U+03BC
		{cframeworkStringInitializer("ms"), 1000000},
		{cframeworkStringInitializer("s"), 1000000000},
		{cframeworkStringInitializer("m"), 60000000000ULL},
		{cframeworkStringInitializer("h"), 3600000000000ULL},
	};
	for (usize i = 0; i < sizeof(units) / sizeof(units[0]); i++) {
		if (strings.Equal(unit, units[i].name)) {
			*nanoseconds = units[i].nanoseconds;
			return true;
		}
	}
	return false;
}

error cframework_chrono_ParseDuration(string text, DurationRef value) {
	Ensure(value != nil);
	usize at = 0;
	bool negative = false;
	if (text.Length > 0 && (text.Data[0] == '-' || text.Data[0] == '+')) {
		negative = text.Data[0] == '-';
		at = 1;
	}
	if (text.Length - at == 1 && text.Data[at] == '0') {
		*value = 0;
		return nil;
	}
	if (at == text.Length) {
		return strconv.ErrSyntax;
	}

	uint64 total = 0;
	while (at < text.Length) {
		if (!(text.Data[at] == '.' || parseIsDigit(text.Data[at]))) {
			return strconv.ErrSyntax;
		}
		usize start = at;
		uint64 whole;
		if (!parseLeadingInteger(text, &at, &whole)) {
			return strconv.ErrRange;
		}
		bool before = at != start;
		uint64 fraction = 0;
		float64 scale = 1;
		bool after = false;
		if (at < text.Length && text.Data[at] == '.') {
			at++;
			usize fractionStart = at;
			fraction = parseLeadingFraction(text, &at, &scale);
			after = at != fractionStart;
		}
		if (!before && !after) {
			return strconv.ErrSyntax;  // no digits, as in ".s"
		}

		usize unitStart = at;
		while (at < text.Length && text.Data[at] != '.' && !parseIsDigit(text.Data[at])) {
			at++;
		}
		uint64 unit;
		if (at == unitStart || !parseUnit(part(text, unitStart, at), &unit)) {
			return strconv.ErrSyntax;  // a missing or unknown unit
		}
		if (whole > parseLimit / unit) {
			return strconv.ErrRange;
		}
		whole *= unit;
		if (fraction > 0) {
			whole += (uint64)((float64)fraction * ((float64)unit / scale));	 // float64 keeps fractions of hours exact to the nanosecond
			if (whole > parseLimit) {
				return strconv.ErrRange;
			}
		}
		total += whole;
		if (total > parseLimit) {
			return strconv.ErrRange;
		}
	}
	if (negative) {
		*value = total == parseLimit ? int64Min : -(Duration)total;
		return nil;
	}
	if (total > parseLimit - 1) {
		return strconv.ErrRange;
	}
	*value = (Duration)total;
	return nil;
}
