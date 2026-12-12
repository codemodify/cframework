#include <cframework/network/dns>
#include <cframework/network/net>
#include <cframework/strconv>

// net.Dial and net.Listen, as Go's: "host:port" to a connected or a listening socket, in one call. The host is an
// address, nothing (":5959"), or a name, which dns.Lookup answers; so a program that uses sockets has the DNS
// block too, as Go's net package does its own lookups.

// "host:port" split at the last colon outside brackets; false when there is no port, or it is not one
static bool splitHostPort(string address, stringRef host, uint16Ref port) {
	for (usize i = len(address); i > 0; i--) {
		char c = at(address, i - 1);
		if (c == ']') {
			return false;
		}
		if (c == ':') {
			uint64 number = 0;
			if (strconv.ParseUint(part(address, i, len(address)), &number) != nil || number > uint16Max) {
				return false;
			}
			*host = part(address, 0, i - 1);
			*port = (uint16)number;
			return true;
		}
	}
	return false;
}

// written as an address, not a name: brackets, or nothing but digits and dots
static bool looksLikeAnAddress(string host) {
	if (len(host) > 0 && at(host, 0) == '[') {
		return true;
	}
	for (usize i = 0; i < len(host); i++) {
		char c = at(host, i);
		if (c != '.' && (c < '0' || c > '9')) {
			return false;
		}
	}
	return true;
}

// the addresses `address` stands for, from the allocator: the one written, a name's, or, with the host left out,
// every interface to listen on or this machine to dial, IPv6 first
static error resolve(AllocatorRef allocator, string address, bool listening, AddressListRef found) {
	*found = AddressListNew(allocator, (ListOptions){.Capacity = 2});
	string host = {};
	uint16 port = 0;
	if (!splitHostPort(address, &host, &port)) {
		return strconv.ErrSyntax;
	}
	if (len(host) == 0) {
		return listening ? append(found, net.AnyAddress(net.IPv6, port), net.AnyAddress(net.IPv4, port))
						 : append(found, net.LoopbackAddress(net.IPv6, port), net.LoopbackAddress(net.IPv4, port));
	}
	Address parsed = {};
	error err = net.ParseAddress(address, &parsed);
	if (err == nil) {
		return append(found, parsed);
	}
	if (looksLikeAnAddress(host)) {
		return err;
	}
	AddressListDelete(found);
	err = dns.Lookup(allocator, host, found);
	for (usize i = 0; err == nil && i < len(*found); i++) {
		at(*found, i).Port = port;
	}
	return err;
}

error cframework_net_Listen(AllocatorRef allocator, SocketKind kind, string address, ListenOptions options, SocketRefRef socket) {
	Ensure(socket != nil);
	*socket = nil;
	AddressList found;
	error err = resolve(allocator, address, true, &found);
	for (usize i = 0; err == nil && i < len(found); i++) {
		Address on = at(found, i);
		err = net.NewSocket(allocator, socket, kind, on.Family);
		if (err == errors.NotSupported && i + 1 < len(found)) {
			err = nil;	// no IPv6 here: the next address
			continue;
		}
		err = err != nil ? err : net.Bind(*socket, on);
		err = err != nil || kind != net.Tcp ? err : cframeworkSocketListen(*socket, options.Backlog);
		if (err != nil) {
			net.DeleteSocket(socket);	 // a port in use is said, never hidden behind another address
		}
		break;
	}
	AddressListDelete(&found);
	return err;
}

error cframework_net_Dial(AllocatorRef allocator, SocketKind kind, string address, SocketRefRef socket) {
	Ensure(socket != nil);
	*socket = nil;
	AddressList found;
	error err = resolve(allocator, address, false, &found);
	error last = err;
	for (usize i = 0; err == nil && i < len(found); i++) {
		Address to = at(found, i);
		last = net.NewSocket(allocator, socket, kind, to.Family);
		last = last != nil ? last : net.Connect(*socket, to);
		if (last == nil) {
			break;
		}
		net.DeleteSocket(socket);
	}
	AddressListDelete(&found);
	return last != nil || *socket != nil ? last : errors.NotFound;	 // nothing to try
}
