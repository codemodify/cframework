//
// sockets: UDP and TCP on loopback, from plain threads: each call waits as long as the socket's timeouts allow.
// Addresses are values: parsed, formatted, compared. And the machine's network interfaces.
//
//		brick build && output/linux-amd64-debug/sockets
//

#include <cframework/concurrency/threads>
#include <cframework/network/net>
#include <cframework/os>
#include <cframework/runtime>
#include <cframework/strings>

// UDP: a datagram to a socket of our own, on loopback; port 0 lets the OS choose
static error SendOneDatagram(AllocatorRef allocator) {
	Deferred(net, DeleteSocket) SocketRef server = nil;
	Deferred(net, DeleteSocket) SocketRef client = nil;
	error err = net.NewSocket(allocator, &server, net.Udp, net.IPv4);
	err = err != nil ? err : net.NewSocket(allocator, &client, net.Udp, net.IPv4);
	err = err != nil ? err : net.Bind(server, net.LoopbackAddress(net.IPv4, 0));
	Address at = {};
	err = err != nil ? err : net.LocalAddress(server, &at);
	if (err != nil) {
		return err;
	}
	net.SetTimeouts(server, 2 * chrono.Second, 0);  // a receive waits at most this long, then errors.Timeout
	err = net.SendStringTo(client, NewStringOf("ping"), at);
	byte heard[64];
	usize count = 0;
	Address from = {};
	err = err != nil ? err : net.ReceiveFrom(server, NewArrayOf(byte, heard), &count, &from);
	if (err == nil) {
		os.WriteStdout(strings.Format("UDP: {} heard \"{}\" from {}\n", FormatAddress(at), FormatString((string){(char const*)heard, count}), FormatAddress(from)));
	}
	return err;
}

// a TCP server on a thread: one connection, whose words come back in capitals
static error Answer(pointer context) {
	SocketRef listener = context;
	Deferred(net, DeleteSocket) SocketRef connection = nil;
	error err = net.Accept(listener, memory.System(), &connection, nil);
	byte heard[64];
	usize count = 0;
	err = err != nil ? err : net.Receive(connection, NewArrayOf(byte, heard), &count);
	for (usize i = 0; i < count; i++) {
		heard[i] = heard[i] >= 'a' && heard[i] <= 'z' ? (byte)(heard[i] - 'a' + 'A') : heard[i];
	}
	return err != nil ? err : net.Send(connection, byteArrayView(part(NewArrayOf(byte, heard), 0, count)), nil);
}

// TCP: a listener, a thread that answers one connection, and a client
static error CallOnce(AllocatorRef allocator) {
	Deferred(net, DeleteSocket) SocketRef listener = nil;
	Deferred(net, DeleteSocket) SocketRef caller = nil;
	error err = net.Listen(allocator, net.Tcp, NewStringOf("127.0.0.1:0"), (ListenOptions){}, &listener);	// port 0: the OS picks
	Address at = {};
	err = err != nil ? err : net.LocalAddress(listener, &at);
	if (err != nil) {
		return err;
	}
	net.SetTimeouts(listener, 2 * chrono.Second, 0);  // Accept waits at most this long, should the client fail
	ThreadRef answering = threads.New(allocator, Answer, listener, (ThreadOptions){});
	if (answering == nil) {
		return errors.OutOfMemory;
	}
	err = net.Dial(allocator, net.Tcp, strings.Format("{}", FormatAddress(at)), &caller);	// as Go's net.Dial
	err = err != nil ? err : net.SendString(caller, NewStringOf("hello, tcp"), nil);	// all of it, or an error
	byte heard[64];
	usize count = 0;
	err = err != nil ? err : net.Receive(caller, NewArrayOf(byte, heard), &count);
	if (err == nil) {
		os.WriteStdout(strings.Format("TCP: heard back \"{}\"\n", FormatString((string){(char const*)heard, count})));
	}
	error answered = threads.Wait(answering);
	threads.Delete(&answering);
	return err != nil ? err : answered;
}

error Main() {
	AllocatorRef allocator = runtime.Allocator();
	// addresses are values of 24 bytes: no allocation, copied and compared freely
	Address relay;
	error err = net.ParseAddress(NewStringOf("[2001:db8::1]:5959"), &relay);
	if (err != nil) {
		return err;
	}
	os.WriteStdout(strings.Format("parsed {}; the same as itself: {}\n", FormatAddress(relay), FormatBool(net.AddressEqual(relay, relay))));

	err = SendOneDatagram(allocator);
	err = err != nil ? err : CallOnce(allocator);
	if (err != nil) {
		return err;
	}

	// the machine's network interfaces, and their addresses with prefixes
	NetworkInterfaceListing interfaces = {};
	err = net.ReadInterfaces(allocator, &interfaces);
	for (usize i = 0; err == nil && i < len(interfaces.Interfaces); i++) {
		NetworkInterface adapter = at(interfaces.Interfaces, i);
		os.WriteStdout(strings.Format("interface {}: {}, MTU {}, {} addresses\n", FormatString(adapter.Name), FormatString(adapter.Up ? NewStringOf("up") : NewStringOf("down")),
					  FormatUint(adapter.Mtu), FormatUint(len(adapter.Addresses))));
	}
	net.DeleteInterfaceListing(&interfaces);
	return err;
}
