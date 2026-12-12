#include <cframework/testing>

#include <cframework/concurrency/eventloop>
#include <cframework/memory>
#include <cframework/network/dns>
#include <cframework/network/net>

// Only names every machine answers without a network: test machines, emulators and the Windows VM have none.

static bool IsLoopback(Address address) {
	return net.AddressEqual(address, net.LoopbackAddress(net.IPv4, 0)) || net.AddressEqual(address, net.LoopbackAddress(net.IPv6, 0));
}

// ~~~~ on a plain thread

Test(cframework/network/dns, LocalhostIsTheLoopback) {
	MemoryCheckRef check = memory.NewCheck(memory.System());
	AddressList found = {};
	Check(dns.Lookup(memory.CheckAllocator(check), NewStringOf("localhost"), &found) == nil);
	Check(found.Length >= 1);
	usize loopbacks = 0;
	for (usize i = 0; i < found.Length; i++) {
		Address address = at(found, i);
		loopbacks += IsLoopback(address);
		Check(address.Port == 0);
		for (usize j = 0; j < i; j++) {
			Check(!net.AddressEqual(at(found, j), address));	 // each address once
		}
	}
	Check(loopbacks == found.Length);
	AddressListDelete(&found);
	Check(memory.CheckReport(check) == 0);
	memory.DeleteCheck(&check);
}

Test(cframework/network/dns, AnAddressInTextIsItsOwnAnswer) {
	AddressList found = {};
	Check(dns.Lookup(memory.System(), NewStringOf("192.0.2.7"), &found) == nil);
	Address expected = {};
	Check(net.ParseAddress(NewStringOf("192.0.2.7"), &expected) == nil);
	Check(found.Length == 1 && net.AddressEqual(at(found, 0), expected));
	AddressListDelete(&found);

	Check(dns.Lookup(memory.System(), NewStringOf("2001:db8::5"), &found) == nil);
	Check(net.ParseAddress(NewStringOf("2001:db8::5"), &expected) == nil);
	Check(found.Length == 1 && net.AddressEqual(at(found, 0), expected));
	AddressListDelete(&found);
}

Test(cframework/network/dns, WhatCannotBeANameHasNoAddresses) {
	char longName[300];
	memset(longName, 'a', sizeof(longName));
	string notNames[] = {NewStringOf(""), {longName, sizeof(longName)}, NewStringOf("local\0host")};
	for (usize i = 0; i < sizeof(notNames) / sizeof(notNames[0]); i++) {
		AddressList found = {};
		Check(dns.Lookup(memory.System(), notNames[i], &found) == dns.ErrNoSuchHost);
		Check(found.Length == 0 && found.Data == nil);
	}
}

// a name under .invalid never exists (RFC 6761); without a network the resolver may say it could not ask instead
Test(cframework/network/dns, AnInvalidNameIsNotFound) {
	AddressList found = {};
	error err = dns.Lookup(memory.System(), NewStringOf("nothing-here.invalid"), &found);
	Check(err == dns.ErrNoSuchHost || err == dns.ErrNoAnswer);
	Check(found.Length == 0);
}

Test(cframework/network/dns, ALookupReportsOutOfMemory) {
	MemoryCheckRef check = memory.NewCheck(memory.System());
	memory.CheckFailAllocation(check, 1);
	AddressList found = {};
	Check(dns.Lookup(memory.CheckAllocator(check), NewStringOf("localhost"), &found) == errors.OutOfMemory);
	Check(found.Length == 0);
	Check(memory.CheckReport(check) == 0);
	memory.DeleteCheck(&check);
}

// ~~~~ on an event loop

typedef struct {
	NameLookupRef lookup;
	error err;
	usize addresses;
	bool loopbacksOnly;
	int32 answers;
} Asked;
DefineRef(Asked);

static void OnFound(pointer context, error err, AddressArrayMC addresses) {
	AskedRef asked = context;
	asked->answers++;
	asked->err = err;
	asked->addresses = addresses.Length;
	asked->loopbacksOnly = true;
	for (usize i = 0; i < addresses.Length; i++) {
		asked->loopbacksOnly = asked->loopbacksOnly && IsLoopback(at(addresses, i));
	}
	dns.DeleteLookup(&asked->lookup);  // inside its own code
}

Test(cframework/network/dns, TheAnswerComesToTheLoop) {
	EventLoopRef loop = eventloop.New(memory.System());
	Asked asked = {};
	asked.lookup = dns.StartLookup(loop, NewStringOf("localhost"), OnFound, &asked);
	Check(asked.lookup != nil);
	Check(asked.answers == 0);	// never inside the call
	Check(eventloop.Run(loop) == nil);	// ends once the lookup is gone: nothing else is watched
	Check(asked.answers == 1 && asked.err == nil && asked.addresses >= 1 && asked.loopbacksOnly);
	Check(asked.lookup == nil);

	Asked wrong = {};
	wrong.lookup = dns.StartLookup(loop, NewStringOf(""), OnFound, &wrong);
	Check(eventloop.Run(loop) == nil);
	Check(wrong.answers == 1 && wrong.err == dns.ErrNoSuchHost && wrong.addresses == 0);
	eventloop.Delete(&loop);
}

static void OnFoundNever(pointer context, error err, AddressArrayMC addresses) {
	(void)err, (void)addresses;
	((AskedRef)context)->answers++;
}

// dropped at every stage: waiting in the queue, being looked up, answered but not yet taken
Test(cframework/network/dns, ALookupDeletedBeforeItsAnswerIsDropped) {
	EventLoopRef loop = eventloop.New(memory.System());
	enum { many = 40 };
	static Asked dropped[many];
	for (usize i = 0; i < many; i++) {
		dropped[i] = (Asked){};
		dropped[i].lookup = dns.StartLookup(loop, NewStringOf("localhost"), OnFoundNever, &dropped[i]);
		Check(dropped[i].lookup != nil);
		if (i % 2 == 0) {
			dns.DeleteLookup(&dropped[i].lookup);  // at once
		}
	}
	for (usize i = 1; i < many; i += 2) {
		dns.DeleteLookup(&dropped[i].lookup);  // a little later
	}
	Asked kept = {};
	kept.lookup = dns.StartLookup(loop, NewStringOf("localhost"), OnFound, &kept);
	Check(eventloop.Run(loop) == nil);
	Check(kept.answers == 1 && kept.err == nil);
	usize answered = 0;
	for (usize i = 0; i < many; i++) {
		answered += (usize)dropped[i].answers;
	}
	Check(answered == 0);
	eventloop.Delete(&loop);
}

static void LookUpOnTheLoop(pointer context) {
	(void)context;
	AddressList found = {};
	CheckPanics("dns.Lookup waits for the answer", (void)!dns.Lookup(memory.System(), NewStringOf("localhost"), &found));
}

Test(cframework/network/dns, WaitingOnALoopPanics) {
	EventLoopRef loop = eventloop.New(memory.System());
	TimerRef timer = eventloop.NewTimer(loop, 0, 0, LookUpOnTheLoop, nil);
	Check(eventloop.Run(loop) == nil);
	eventloop.DeleteTimer(&timer);
	eventloop.Delete(&loop);
}

// a loop from an arena: deleting the arena deletes its lookups first, answered or not
Test(cframework/network/dns, AnArenaDeletesItsLookups) {
	MemoryCheckRef check = memory.NewCheck(memory.System());
	ArenaRef arena = memory.NewArena(memory.CheckAllocator(check));
	EventLoopRef loop = eventloop.New(memory.ArenaAllocator(arena));
	Asked pending = {};
	pending.lookup = dns.StartLookup(loop, NewStringOf("localhost"), OnFoundNever, &pending);
	Check(pending.lookup != nil);
	memory.DeleteArena(&arena);
	Check(pending.answers == 0);
	Check(memory.CheckReport(check) == 0);
	memory.DeleteCheck(&check);
}
