#define WIN32_LEAN_AND_MEAN
#define UNICODE

#include "resolve.h"

#include <cframework/concurrency/locks>

#if defined(cframework_os_windows)

#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>

// GetAddrInfoW needs Winsock started; the net block starts it too, and Windows counts the starts
static Once winsockReady;

static error startWinsock(void) {
	WSADATA data;
	return WSAStartup(MAKEWORD(2, 2), &data) == 0 ? nil : errors.NotSupported;
}

static error dnsError(int status) {
	switch (status) {
	case WSAHOST_NOT_FOUND:
	case WSANO_DATA:  // the name exists, without addresses
		return dns.ErrNoSuchHost;
	case WSATRY_AGAIN:	  // no answer in time
	case WSANO_RECOVERY:  // the name servers failed
		return dns.ErrNoAnswer;
	case WSA_NOT_ENOUGH_MEMORY:
		return errors.OutOfMemory;
	default:
		return errors.System;
	}
}

error cframeworkDnsResolve(AllocatorRef allocator, string name, AddressListRef addresses) {
	*addresses = (AddressList){};	 // nothing allocated until there is something to hold
	char terminated[cframeworkDnsNameSize];
	if (!cframeworkDnsName(name, terminated)) {
		return dns.ErrNoSuchHost;
	}
	error err = locks.RunOnce(&winsockReady, startWinsock);
	if (err != nil) {
		return err;
	}
	// the wide call, so a name in any script reaches the resolver as it is
	wchar_t wide[cframeworkDnsNameSize];
	if (MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, terminated, -1, wide, cframeworkDnsNameSize) == 0) {
		return dns.ErrNoSuchHost;  // not UTF-8, or longer in UTF-16 than any name
	}
	ADDRINFOW hints = {.ai_family = AF_UNSPEC, .ai_socktype = SOCK_STREAM};
	ADDRINFOW* found = nil;
	int status = GetAddrInfoW(wide, nil, &hints, &found);
	if (status != 0) {
		return dnsError(status);
	}
	usize count = 0;
	for (ADDRINFOW* entry = found; entry != nil; entry = entry->ai_next) {
		count += entry->ai_family == AF_INET || entry->ai_family == AF_INET6;
	}
	err = count > 0 ? nil : dns.ErrNoSuchHost;
	if (err == nil) {
		*addresses = AddressListNew(allocator, (ListOptions){.Capacity = count, .Limit = count});	// one allocation
		err = addresses->Data != nil ? nil : errors.OutOfMemory;
	}
	for (ADDRINFOW* entry = found; err == nil && entry != nil; entry = entry->ai_next) {
		if (entry->ai_family == AF_INET || entry->ai_family == AF_INET6) {
			err = cframeworkDnsAdd(addresses, cframeworkAddressOfNative(entry->ai_addr));
		}
	}
	FreeAddrInfoW(found);
	if (err != nil) {
		AddressListDelete(addresses);
	}
	return err;
}

#endif
