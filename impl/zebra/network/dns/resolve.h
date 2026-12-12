#ifndef cframework_impl_zebra_network_dns_resolve_h
#define cframework_impl_zebra_network_dns_resolve_h

// What the DNS block's files share. dns.c has the portable part: the lookups' queue, their threads, and how an
// answer gets back to its loop. Each platform's file (dns_unix.c, dns_windows.c) asks the C library.

#include <cframework/network/dns>

// longest name passed to the C library: 253 bytes, a final dot, and the terminator
enum { cframeworkDnsNameSize = 256 };

// `name` terminated in `terminated`, or false when it cannot be a name: empty, too long, or holding a zero byte
bool cframeworkDnsName(string name, char terminated[cframeworkDnsNameSize]);

// adds `address` unless the list has it already: some resolvers repeat an address
[[nodiscard]] error cframeworkDnsAdd(AddressListRef addresses, Address address);

// the platform's: asks the C library and waits for the answer; on an error the list is empty
[[nodiscard]] error cframeworkDnsResolve(AllocatorRef allocator, string name, AddressListRef addresses);

#endif
