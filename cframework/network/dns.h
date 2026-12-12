#ifndef cframework_network_dns_h
#define cframework_network_dns_h

//
// cframework/network/dns: names to addresses, through the C library, so /etc/hosts, nsswitch and the OS's own
// resolver settings apply as users expect.
// design.md section 12 ("DNS"); under-the-hood.md section 14.
//
//		AddressList found;
//		error err = dns.Lookup(allocator, NewStringOf("relay.example.com"), &found);	// a plain thread: waits
//		at(found, 0).Port = 5959;
//		...
//		AddressListDelete(&found);
//
//		NameLookupRef lookup = dns.StartLookup(loop, name, OnFound, session);	// event-loop code: OnFound gets the answer
//		...
//		dns.DeleteLookup(&lookup);	// after the answer, or before it to drop it
//
// Every address of the name comes back, in the C library's order (RFC 6724): IPv6 first when this machine can
// reach IPv6. An IP address written as text is its own answer, without a lookup. The ports are 0.
//

#include <cframework/concurrency/eventloop>
#include <cframework/memory>
#include <cframework/network/net>
#include <cframework/types>

cframeworkDeclarePackageError(dns, ErrNoSuchHost);	// the name has no addresses, or is not a name
cframeworkDeclarePackageError(dns, ErrNoAnswer);	// the name servers did not answer, or failed

// the addresses of `name`, from the allocator; on an error the list is empty. On a plain thread it waits for the
// answer; on an event loop's thread it panics, since the loop would stop: event-loop code uses dns.StartLookup.
// dns.ErrNoSuchHost, dns.ErrNoAnswer, errors.OutOfMemory.
[[nodiscard]] error cframework_dns_Lookup(AllocatorRef allocator, string name, AddressListRef addresses);

// the answer, on the loop's thread; the addresses stay valid until the lookup is deleted
typedef void (*LookupCode)(pointer context, error err, AddressArrayMC addresses);

typedef struct NameLookup NameLookup;  // contents private to the implementation
DefineRef(NameLookup);

// looks `name` up on the DNS block's own threads (started at the first lookup, never more than two), and gives the
// answer to `code` on the loop's thread: always later, never inside this call. nil: out of memory or threads.
NameLookupRef cframework_dns_StartLookup(EventLoopRef loop, string name, LookupCode code, pointer context);

// after the answer, frees it; before, drops it, and `code` never runs. Also inside `code`; usable with Deferred.
// A lookup is deleted before its loop; an arena the loop came from deletes its lookups first by itself.
void cframework_dns_DeleteLookup(NameLookupRefRef lookup);

// ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~
// The package: cframework_dns_<Name> above is called or read as dns.<Name>. The table is constant, so an
// optimised build calls the functions directly and folds the constants.

typedef struct {
	typeof(cframework_dns_Lookup)* Lookup cframeworkMustUse;
	typeof(cframework_dns_StartLookup)* StartLookup;
	typeof(cframework_dns_DeleteLookup)* DeleteLookup;
	error ErrNoSuchHost;
	error ErrNoAnswer;
} cframeworkDnsPackage;

[[maybe_unused]] static cframeworkDnsPackage const dns = {
	.Lookup = cframework_dns_Lookup,
	.StartLookup = cframework_dns_StartLookup,
	.DeleteLookup = cframework_dns_DeleteLookup,
	.ErrNoSuchHost = &cframework_dns_ErrNoSuchHost,
	.ErrNoAnswer = &cframework_dns_ErrNoAnswer,
};

#endif
