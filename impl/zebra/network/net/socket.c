#include <cframework/network/net>
#include <cframework/strconv>
#include <cframework/strings>

#include <stdlib.h>	 // qsort

// What every platform shares: the block's errors, and addresses as text. Parsing takes only the forms
// ParseAddress names, strictly: no octal or shortened IPv4 ("010.1", "1.2.3"), as inet_aton would take.

cframeworkDefinePackageError(net, ErrAddressInUse, "address in use");
cframeworkDefinePackageError(net, ErrAddressNotAvailable, "address not available");
cframeworkDefinePackageError(net, ErrConnectionRefused, "connection refused");
cframeworkDefinePackageError(net, ErrConnectionReset, "connection reset");
cframeworkDefinePackageError(net, ErrHostUnreachable, "host unreachable");
cframeworkDefinePackageError(net, ErrNetworkUnreachable, "network unreachable");
cframeworkDefinePackageError(net, ErrWouldBlock, "would block");
cframeworkDefinePackageError(net, ErrMessageTooLong, "message too long");

// the platform's, in socket_unix.c and socket_windows.c: an interface's index from its name, and its name from the
// index (0 when it has none worth showing)
bool cframeworkSocketInterfaceIndex(string name, uint32Ref index);
usize cframeworkSocketInterfaceName(uint32 index, charArray into);

void cframeworkSortInterfaces(NetworkInterfaceListRef interfaces);

// ~~~~ parsing

static bool isDigit(char c) { return c >= '0' && c <= '9'; }

static int32 hexValue(char c) {
	if (isDigit(c)) {
		return c - '0';
	}
	if (c >= 'a' && c <= 'f') {
		return c - 'a' + 10;
	}
	if (c >= 'A' && c <= 'F') {
		return c - 'A' + 10;
	}
	return -1;
}

// decimal digits only, at most `limit`
static bool parseDecimal(string text, uint64 limit, uint64Ref value) {
	if (text.Length == 0 || text.Length > 10) {
		return false;
	}
	uint64 number = 0;
	for (usize i = 0; i < text.Length; i++) {
		if (!isDigit(text.Data[i])) {
			return false;
		}
		number = number * 10 + (uint64)(text.Data[i] - '0');
	}
	if (number > limit) {
		return false;
	}
	*value = number;
	return true;
}

// four parts of 0-255, without leading zeros
static bool parseIPv4(string text, byte bytes[4]) {
	usize at = 0;
	for (int32 part = 0; part < 4; part++) {
		usize start = at;
		while (at < text.Length && isDigit(text.Data[at])) {
			at++;
		}
		uint64 value;
		string digits = part(text, start, at);
		if ((digits.Length > 1 && digits.Data[0] == '0') || !parseDecimal(digits, 255, &value)) {
			return false;
		}
		bytes[part] = (byte)value;
		if (part < 3) {
			if (at >= text.Length || text.Data[at] != '.') {
				return false;
			}
			at++;
		}
	}
	return at == text.Length;
}

// RFC 4291's text form: eight groups of up to four hex digits, one "::" for a run of zero groups, and the last two
// groups optionally written as IPv4
static bool parseIPv6(string text, byte bytes[16]) {
	uint16 groups[8] = {};
	int32 count = 0;
	int32 gap = -1;	 // where "::" stands, in groups
	usize at = 0;
	if (text.Length >= 2 && text.Data[0] == ':' && text.Data[1] == ':') {
		gap = 0;
		at = 2;
	}
	while (at < text.Length) {
		usize start = at;
		while (at < text.Length && hexValue(text.Data[at]) >= 0) {
			at++;
		}
		if (at < text.Length && text.Data[at] == '.') {
			byte ipv4[4];
			if (count > 6 || !parseIPv4(part(text, start, text.Length), ipv4)) {
				return false;
			}
			groups[count++] = (uint16)(ipv4[0] << 8 | ipv4[1]);
			groups[count++] = (uint16)(ipv4[2] << 8 | ipv4[3]);
			at = text.Length;
			break;
		}
		if (at == start || at - start > 4 || count == 8) {
			return false;
		}
		uint32 group = 0;
		for (usize i = start; i < at; i++) {
			group = group << 4 | (uint32)hexValue(text.Data[i]);
		}
		groups[count++] = (uint16)group;
		if (at == text.Length) {
			break;
		}
		if (text.Data[at] != ':') {
			return false;
		}
		at++;
		if (at < text.Length && text.Data[at] == ':') {
			if (gap >= 0) {
				return false;  // a second "::"
			}
			gap = count;
			at++;
		} else if (at == text.Length) {
			return false;  // a lone ':' at the end
		}
	}
	if (gap < 0 ? count != 8 : count > 7) {
		return false;
	}
	uint16 full[8] = {};
	int32 tail = gap < 0 ? 0 : count - gap;
	for (int32 i = 0; i < count - tail; i++) {
		full[i] = groups[i];
	}
	for (int32 i = 0; i < tail; i++) {
		full[8 - tail + i] = groups[gap + i];
	}
	for (int32 i = 0; i < 8; i++) {
		bytes[2 * i] = (byte)(full[i] >> 8);
		bytes[2 * i + 1] = (byte)full[i];
	}
	return true;
}

// "%eth0" or "%2", after an IPv6 address
static error parseScope(string text, uint32Ref scope) {
	uint64 number;
	if (parseDecimal(text, uint32Max, &number)) {
		*scope = (uint32)number;
		return nil;
	}
	if (text.Length == 0) {
		return strconv.ErrSyntax;
	}
	return cframeworkSocketInterfaceIndex(text, scope) ? nil : errors.NotFound;
}

error cframework_net_ParseAddress(string text, AddressRef address) {
	Ensure(address != nil);
	*address = (Address){};
	Address parsed = {};
	string host = text;
	string port = {};
	bool bracketed = text.Length > 0 && text.Data[0] == '[';
	if (bracketed) {
		usize close = 1;
		while (close < text.Length && text.Data[close] != ']') {
			close++;
		}
		if (close == text.Length) {
			return strconv.ErrSyntax;
		}
		host = part(text, 1, close);
		string rest = part(text, close + 1, text.Length);
		if (rest.Length > 0) {
			if (rest.Data[0] != ':' || rest.Length == 1) {
				return strconv.ErrSyntax;
			}
			port = part(rest, 1, rest.Length);
		}
	} else {
		usize colons = 0;
		usize last = 0;
		for (usize i = 0; i < text.Length; i++) {
			if (text.Data[i] == ':') {
				colons++;
				last = i;
			}
		}
		if (colons == 1) {	// "192.0.2.1:5959"; two or more is IPv6 without a port
			host = part(text, 0, last);
			port = part(text, last + 1, text.Length);
			if (port.Length == 0) {
				return strconv.ErrSyntax;
			}
		}
	}
	if (port.Length > 0) {
		uint64 number;
		if (!parseDecimal(port, uint16Max, &number)) {
			return strconv.ErrSyntax;
		}
		parsed.Port = (uint16)number;
	}

	string scope = {};
	for (usize i = 0; i < host.Length; i++) {
		if (host.Data[i] == '%') {
			scope = part(host, i + 1, host.Length);
			host = part(host, 0, i);
			if (scope.Length == 0) {
				return strconv.ErrSyntax;
			}
			break;
		}
	}
	if (!bracketed && scope.Length == 0 && parseIPv4(host, parsed.Bytes)) {
		parsed.Family = net.IPv4;
	} else if (parseIPv6(host, parsed.Bytes)) {
		parsed.Family = net.IPv6;
		if (scope.Length > 0) {
			error err = parseScope(scope, &parsed.Scope);
			if (err != nil) {
				return err;
			}
		}
	} else {
		return strconv.ErrSyntax;
	}
	*address = parsed;
	return nil;
}

// ~~~~ formatting

static usize writeDecimal(char* text, uint32 number) {
	char digits[10];
	usize count = 0;
	do {
		digits[count++] = (char)('0' + number % 10);
		number /= 10;
	} while (number > 0);
	for (usize i = 0; i < count; i++) {
		text[i] = digits[count - 1 - i];
	}
	return count;
}

static usize writeIPv4(char* text, byte const bytes[4]) {
	usize at = 0;
	for (int32 i = 0; i < 4; i++) {
		if (i > 0) {
			text[at++] = '.';
		}
		at += writeDecimal(text + at, bytes[i]);
	}
	return at;
}

// RFC 5952: lowercase, no leading zeros, the longest run of two or more zero groups (the first, on a tie) as "::";
// an IPv4-mapped address ends in IPv4's form
static usize writeIPv6(char* text, byte const bytes[16]) {
	static char const digits[] = "0123456789abcdef";
	uint16 groups[8];
	for (int32 i = 0; i < 8; i++) {
		groups[i] = (uint16)(bytes[2 * i] << 8 | bytes[2 * i + 1]);
	}
	bool mapped = groups[0] == 0 && groups[1] == 0 && groups[2] == 0 && groups[3] == 0 && groups[4] == 0 && groups[5] == 0xFFFF;
	int32 shown = mapped ? 6 : 8;
	int32 runStart = -1;
	int32 runLength = 0;
	for (int32 i = 0; i < shown;) {
		if (groups[i] != 0) {
			i++;
			continue;
		}
		int32 start = i;
		while (i < shown && groups[i] == 0) {
			i++;
		}
		if (i - start > runLength && i - start >= 2) {
			runStart = start;
			runLength = i - start;
		}
	}
	usize at = 0;
	for (int32 i = 0; i < shown; i++) {
		if (i == runStart) {
			text[at++] = ':';
			text[at++] = ':';
			i += runLength - 1;
			continue;
		}
		if (i > 0 && text[at - 1] != ':') {
			text[at++] = ':';
		}
		bool started = false;
		for (int32 shift = 12; shift >= 0; shift -= 4) {
			uint32 digit = (uint32)(groups[i] >> shift) & 15;
			if (digit != 0 || started || shift == 0) {
				text[at++] = digits[digit];
				started = true;
			}
		}
	}
	if (mapped) {
		if (text[at - 1] != ':') {
			text[at++] = ':';
		}
		at += writeIPv4(text + at, bytes + 12);
	}
	return at;
}

void cframeworkFormatAddressWrite(StringBuilderRef builder, FormatValueRefMC value, AllocationSiteRefMC site) {
	AddressRefMC address = value->value.reference;
	char text[128];  // "[", 45 for IPv6 with IPv4 at its end, "%" and a name, "]:", 5 for the port
	usize at = 0;
	switch (address->Family) {
	case cframework_net_NoAddress:
		cframeworkStringBuilderAppend(builder, NewStringOf("none"), site);
		return;
	case cframework_net_IPv4:
		at = writeIPv4(text, address->Bytes);
		break;
	case cframework_net_IPv6:
		if (address->Port != 0) {
			text[at++] = '[';
		}
		at += writeIPv6(text + at, address->Bytes);
		if (address->Scope != 0) {
			text[at++] = '%';
			usize named = cframeworkSocketInterfaceName(address->Scope, (charArray){text + at, sizeof(text) - at - 8});
			at += named > 0 ? named : writeDecimal(text + at, address->Scope);
		}
		if (address->Port != 0) {
			text[at++] = ']';
		}
		break;
	}
	if (address->Port != 0) {
		text[at++] = ':';
		at += writeDecimal(text + at, address->Port);
	}
	cframeworkStringBuilderAppend(builder, (string){text, at}, site);
}

// ~~~~ values

bool cframework_net_AddressEqual(Address a, Address b) {
	if (a.Family != b.Family || a.Port != b.Port || a.Scope != b.Scope) {
		return false;
	}
	usize length = a.Family == net.IPv4 ? 4 : a.Family == net.IPv6 ? 16 : 0;
	return memcmp(a.Bytes, b.Bytes, length) == 0;
}

Address cframework_net_AnyAddress(AddressFamily family, uint16 port) {
	Ensure(family == net.IPv4 || family == net.IPv6);
	Address address = {family, port, 0, {}};
	return address;
}

Address cframework_net_LoopbackAddress(AddressFamily family, uint16 port) {
	Address address = net.AnyAddress(family, port);
	if (family == net.IPv4) {
		address.Bytes[0] = 127;
		address.Bytes[3] = 1;
	} else {
		address.Bytes[15] = 1;
	}
	return address;
}

// ~~~~ interface listings, which the platforms fill

static int compareInterfaces(void const* a, void const* b) {
	uint32 left = ((NetworkInterface const*)a)->Index;
	uint32 right = ((NetworkInterface const*)b)->Index;
	return left < right ? -1 : left > right;
}

void cframeworkSortInterfaces(NetworkInterfaceListRef interfaces) {
	if (interfaces->Length > 1) {
		qsort(interfaces->Data, interfaces->Length, sizeof(NetworkInterface), compareInterfaces);
	}
}

void cframework_net_DeleteInterfaceListing(NetworkInterfaceListingRef listing) {
	Ensure(listing != nil);
	NetworkInterfaceListDelete(&listing->Interfaces);
	InterfaceAddressListDelete(&listing->addresses);
	charListDelete(&listing->names);
}
