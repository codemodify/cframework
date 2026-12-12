// getaddrinfo and its error codes (glibc hides EAI_NODATA and EAI_ADDRFAMILY in strict C); asked for before any
// system header
#define _GNU_SOURCE

#include "resolve.h"

#if defined(cframework_os_unix)

#include <netdb.h>
#include <sys/socket.h>

static error dnsError(int status) {
	switch (status) {
	case EAI_NONAME:
#if defined(EAI_NODATA) && EAI_NODATA != EAI_NONAME
	case EAI_NODATA:  // the name exists, without addresses
#endif
#if defined(EAI_ADDRFAMILY)
	case EAI_ADDRFAMILY:
#endif
		return dns.ErrNoSuchHost;
	case EAI_AGAIN:	 // no answer in time
	case EAI_FAIL:	 // the name servers failed
		return dns.ErrNoAnswer;
	case EAI_MEMORY:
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
	// one entry per address: without a socket type the C library gives each address once per type
	struct addrinfo hints = {.ai_family = AF_UNSPEC, .ai_socktype = SOCK_STREAM};
	struct addrinfo* found = nil;
	int status = getaddrinfo(terminated, nil, &hints, &found);
	if (status != 0) {
		return dnsError(status);
	}
	usize count = 0;
	for (struct addrinfo* entry = found; entry != nil; entry = entry->ai_next) {
		count += entry->ai_family == AF_INET || entry->ai_family == AF_INET6;
	}
	error err = count > 0 ? nil : dns.ErrNoSuchHost;
	if (err == nil) {
		*addresses = AddressListNew(allocator, (ListOptions){.Capacity = count, .Limit = count});	// one allocation
		err = addresses->Data != nil ? nil : errors.OutOfMemory;
	}
	for (struct addrinfo* entry = found; err == nil && entry != nil; entry = entry->ai_next) {
		if (entry->ai_family == AF_INET || entry->ai_family == AF_INET6) {
			err = cframeworkDnsAdd(addresses, cframeworkAddressOfNative(entry->ai_addr));
		}
	}
	freeaddrinfo(found);
	if (err != nil) {
		AddressListDelete(addresses);
	}
	return err;
}

#endif
