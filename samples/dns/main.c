//
// dns: names to addresses through the C library, so /etc/hosts and the OS's resolver settings apply. A plain
// thread waits for the answer; an event loop gets it later, without waiting.
//
//		brick build && output/linux-amd64-debug/dns
//		output/linux-amd64-debug/dns example.com
//

#include <cframework/concurrency/eventloop>
#include <cframework/network/dns>
#include <cframework/os>
#include <cframework/runtime>
#include <cframework/strings>

static void OnFound(pointer context, error err, AddressArrayMC addresses) {	// on the loop, later
	NameLookupRef* lookup = context;
	os.WriteStdout(strings.Format("on an event loop: {} with {} addresses\n", FormatError(err), FormatUint(len(addresses))));
	dns.DeleteLookup(lookup);  // also inside its own code
}

error Main() {
	AllocatorRef allocator = runtime.Allocator();
	stringArrayMC arguments = os.Args();
	string name = len(arguments) > 1 ? at(arguments, 1) : NewStringOf("localhost");

	// on a plain thread: waits; every address, in the order the C library prefers
	AddressList found = {};
	error err = dns.Lookup(allocator, name, &found);
	if (err == dns.ErrNoSuchHost || err == dns.ErrNoAnswer) {
		os.WriteStdout(strings.Format("{}: {}\n", FormatString(name), FormatError(err)));
		return nil;
	}
	if (err != nil) {
		return err;
	}
	for (usize i = 0; i < len(found); i++) {
		os.WriteStdout(strings.Format("{} is {}\n", FormatString(name), FormatAddress(at(found, i))));
	}
	AddressListDelete(&found);

	// on an event loop: the lookup runs on the DNS block's own threads, and the answer comes to OnFound
	EventLoopRef loop = eventloop.New(allocator);
	if (loop == nil) {
		return errors.OutOfMemory;
	}
	NameLookupRef lookup = dns.StartLookup(loop, name, OnFound, &lookup);
	err = lookup != nil ? eventloop.Run(loop) : errors.OutOfMemory;
	eventloop.Delete(&loop);
	return err;
}
