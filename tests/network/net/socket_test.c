#include <cframework/testing>

#include <cframework/chrono>
#include <cframework/concurrency/threads>
#include <cframework/exec>
#include <cframework/memory>
#include <cframework/network/net>
#include <cframework/os>
#include <cframework/strconv>
#include <cframework/strings>

// Everything here talks over the loopback interface, which every machine has, even one without a network (the
// Windows test VM). IPv6 tests return early on a machine without IPv6.

static AllocatorRef Memory(void) { return memory.System(); }

static Address Parsed(char const* text) {
	Address address;
	error err = net.ParseAddress((string){text, strlen(text)}, &address);
	Check(err == nil);
	return address;
}

// the address as FormatAddress writes it, compared with `expected`
static bool Formats(Address address, char const* expected) {
	StringBuilder text = strings.NewBuilder(Memory(), (StringBuilderOptions){});
	strings.AppendFormat(&text, "{}", FormatAddress(address));
	bool same = strings.Equal(strings.Text(&text), (string){expected, strlen(expected)});
	strings.DeleteBuilder(&text);
	return same;
}

static SocketRef Bound(SocketKind kind, Address address) {
	SocketRef socket = nil;
	Check(net.NewSocket(Memory(), &socket, kind, address.Family) == nil);
	if (socket != nil) {
		Check(net.Bind(socket, address) == nil);
	}
	return socket;
}

static Address LocalOf(SocketRef socket) {
	Address address = {};
	Check(net.LocalAddress(socket, &address) == nil);
	return address;
}

static bool HasIPv6(void) {
	SocketRef probe = nil;
	if (net.NewSocket(Memory(), &probe, net.Udp, net.IPv6) != nil) {
		return false;
	}
	bool bound = net.Bind(probe, net.LoopbackAddress(net.IPv6, 0)) == nil;
	net.DeleteSocket(&probe);
	return bound;
}

// brick says so when a test runs under qemu's user mode, which passes most socket options on to the kernel, not all
static bool Emulated(void) {
	string emulator;
	return os.LookupEnv(NewStringOf("BRICK_EMULATOR"), &emulator);
}

// a port nothing listens on: one the OS just gave out and took back
static uint16 ClosedPort(SocketKind kind) {
	SocketRef socket = Bound(kind, net.LoopbackAddress(net.IPv4, 0));
	uint16 port = LocalOf(socket).Port;
	net.DeleteSocket(&socket);
	return port;
}

// ~~~~ addresses

Test(cframework/network/net, AddressesParse) {
	Address v4 = Parsed("192.0.2.1:5959");
	Check(v4.Family == net.IPv4 && v4.Port == 5959 && v4.Bytes[0] == 192 && v4.Bytes[3] == 1);
	Address bare = Parsed("10.0.0.255");
	Check(bare.Family == net.IPv4 && bare.Port == 0 && bare.Bytes[3] == 255);

	Address v6 = Parsed("[2001:db8::1]:443");
	Check(v6.Family == net.IPv6 && v6.Port == 443 && v6.Bytes[0] == 0x20 && v6.Bytes[1] == 0x01 && v6.Bytes[15] == 1);
	Check(Parsed("2001:db8::1").Port == 0);
	Check(Parsed("::").Family == net.IPv6);
	Address mapped = Parsed("::ffff:192.0.2.1");
	Check(mapped.Family == net.IPv6 && mapped.Bytes[10] == 0xFF && mapped.Bytes[12] == 192);
	Address scoped = Parsed("[fe80::1%7]:5959");
	Check(scoped.Scope == 7 && scoped.Port == 5959);
	Check(Parsed("1:2:3:4:5:6:7:8").Bytes[15] == 8);
	Check(Parsed("[::]:65535").Port == 65535);

	char const* wrong[] = {"",
						   "example.com",
						   "example.com:80",
						   "256.0.0.1",
						   "1.2.3",
						   "1.2.3.4.5",
						   "01.2.3.4",
						   "1.2.3.4:",
						   "1.2.3.4:65536",
						   "1.2.3.4:-1",
						   "1.2.3.4%eth0",
						   "[1.2.3.4]:80",
						   "[::1",
						   "[::1]:",
						   "[::1]80",
						   "::1]:80",
						   "1:2:3:4:5:6:7:8:9",
						   "1::2::3",
						   "12345::",
						   ":1",
						   "1:",
						   ":::",
						   "fe80::1%"};
	for (usize i = 0; i < sizeof(wrong) / sizeof(wrong[0]); i++) {
		Address address = {net.IPv4, 1, 0, {1}};
		error err = net.ParseAddress((string){wrong[i], strlen(wrong[i])}, &address);
		Check(err == strconv.ErrSyntax);
		Check(address.Family == net.NoAddress);  // nothing half-parsed
	}
	Address unknown;
	Check(net.ParseAddress(NewStringOf("fe80::1%no-such-interface"), &unknown) == errors.NotFound);
}

Test(cframework/network/net, AddressesFormatInTheShortestForm) {
	Check(Formats(Parsed("192.0.2.1:5959"), "192.0.2.1:5959"));
	Check(Formats(Parsed("192.0.2.1"), "192.0.2.1"));
	Check(Formats(Parsed("2001:0DB8:0000:0000:0000:0000:0000:0001"), "2001:db8::1"));
	Check(Formats(Parsed("[2001:db8::1]:443"), "[2001:db8::1]:443"));
	Check(Formats(Parsed("2001:db8:0:0:1:0:0:1"), "2001:db8::1:0:0:1"));	// the first of two equal runs
	Check(Formats(Parsed("2001:0:0:1:0:0:0:1"), "2001:0:0:1::1"));		// the longest run
	Check(Formats(Parsed("2001:db8:0:1:1:1:1:1"), "2001:db8:0:1:1:1:1:1"));	// one zero group stays
	Check(Formats(Parsed("::"), "::"));
	Check(Formats(Parsed("::1"), "::1"));
	Check(Formats(Parsed("1::"), "1::"));
	Check(Formats(Parsed("::ffff:192.0.2.1"), "::ffff:192.0.2.1"));
	Check(Formats(Parsed("[fe80::1%9999]:80"), "[fe80::1%9999]:80"));	// no such interface: its number
	Check(Formats((Address){}, "none"));
	Check(Formats(net.LoopbackAddress(net.IPv4, 80), "127.0.0.1:80"));
	Check(Formats(net.LoopbackAddress(net.IPv6, 80), "[::1]:80"));
	Check(Formats(net.AnyAddress(net.IPv6, 0), "::"));
}

Test(cframework/network/net, AddressesCompareByValue) {
	Check(net.AddressEqual(Parsed("192.0.2.1:80"), Parsed("192.0.2.1:80")));
	Check(!net.AddressEqual(Parsed("192.0.2.1:80"), Parsed("192.0.2.1:81")));
	Check(!net.AddressEqual(Parsed("192.0.2.1:80"), Parsed("192.0.2.2:80")));
	Check(!net.AddressEqual(Parsed("[::1]:80"), Parsed("127.0.0.1:80")));
	Check(!net.AddressEqual(Parsed("fe80::1%1"), Parsed("fe80::1%2")));
	Check(net.AddressEqual(Parsed("2001:db8::1"), Parsed("2001:DB8:0::1")));
	Check(net.AddressEqual((Address){}, (Address){}));
}

// ~~~~ UDP

Test(cframework/network/net, DatagramsGoBetweenTwoSockets) {
	SocketRef a = Bound(net.Udp, net.LoopbackAddress(net.IPv4, 0));
	SocketRef b = Bound(net.Udp, net.LoopbackAddress(net.IPv4, 0));
	Address fromA = LocalOf(a);
	Check(fromA.Family == net.IPv4 && fromA.Port != 0);
	net.SetTimeouts(b, 5 * chrono.Second, 5 * chrono.Second);
	Check(net.SendStringTo(a, NewStringOf("ping"), LocalOf(b)) == nil);

	byte buffer[64];
	usize count = 0;
	Address from;
	Check(net.ReceiveFrom(b, NewArrayOf(byte, buffer), &count, &from) == nil);
	Check(count == 4 && memcmp(buffer, "ping", 4) == 0);
	Check(net.AddressEqual(from, fromA));

	Check(net.SendStringTo(b, NewStringOf(""), from) == nil);  // an empty datagram is one too
	net.SetTimeouts(a, 5 * chrono.Second, 5 * chrono.Second);
	count = 99;
	Check(net.ReceiveFrom(a, NewArrayOf(byte, buffer), &count, &from) == nil);
	Check(count == 0);
	net.DeleteSocket(&a);
	net.DeleteSocket(&b);
	Check(a == nil && b == nil);
}

Test(cframework/network/net, DatagramsGoOverIPv6) {
	if (!HasIPv6()) {
		return;
	}
	SocketRef a = Bound(net.Udp, net.LoopbackAddress(net.IPv6, 0));
	SocketRef b = Bound(net.Udp, net.LoopbackAddress(net.IPv6, 0));
	Check(LocalOf(a).Family == net.IPv6);
	net.SetTimeouts(b, 5 * chrono.Second, 5 * chrono.Second);
	Check(net.SendStringTo(a, NewStringOf("over six"), LocalOf(b)) == nil);
	byte buffer[64];
	usize count = 0;
	Address from;
	Check(net.ReceiveFrom(b, NewArrayOf(byte, buffer), &count, &from) == nil);
	Check(count == 8 && net.AddressEqual(from, LocalOf(a)));
	net.DeleteSocket(&a);
	net.DeleteSocket(&b);
}

Test(cframework/network/net, AnIPv6SocketHearsIPv4AsIPv4) {
	if (!HasIPv6()) {
		return;
	}
	SocketRef dual = Bound(net.Udp, net.AnyAddress(net.IPv6, 0));
	SocketRef v4 = Bound(net.Udp, net.LoopbackAddress(net.IPv4, 0));
	net.SetTimeouts(dual, 5 * chrono.Second, 5 * chrono.Second);
	net.SetTimeouts(v4, 5 * chrono.Second, 5 * chrono.Second);
	Check(net.SendStringTo(v4, NewStringOf("hello"), net.LoopbackAddress(net.IPv4, LocalOf(dual).Port)) == nil);
	byte buffer[64];
	usize count = 0;
	Address from;
	Check(net.ReceiveFrom(dual, NewArrayOf(byte, buffer), &count, &from) == nil);
	Check(from.Family == net.IPv4);	// not ::ffff:127.0.0.1
	Check(net.AddressEqual(from, LocalOf(v4)));
	Check(net.SendStringTo(dual, NewStringOf("back"), from) == nil);  // and it answers IPv4 as IPv4
	Check(net.ReceiveFrom(v4, NewArrayOf(byte, buffer), &count, &from) == nil);
	Check(count == 4 && from.Port == LocalOf(dual).Port);
	net.DeleteSocket(&dual);
	net.DeleteSocket(&v4);
}

Test(cframework/network/net, ALongDatagramIsReportedAndDropped) {
	SocketRef a = Bound(net.Udp, net.LoopbackAddress(net.IPv4, 0));
	SocketRef b = Bound(net.Udp, net.LoopbackAddress(net.IPv4, 0));
	net.SetTimeouts(b, 5 * chrono.Second, 5 * chrono.Second);
	byte large[100] = {};
	Check(net.SendTo(a, byteArrayView(NewArrayOf(byte, large)), LocalOf(b)) == nil);
	Check(net.SendStringTo(a, NewStringOf("ok"), LocalOf(b)) == nil);
	byte small[10];
	usize count = 99;
	Address from;
	Check(net.ReceiveFrom(b, NewArrayOf(byte, small), &count, &from) == net.ErrMessageTooLong);
	Check(count == 0);
	Check(net.ReceiveFrom(b, NewArrayOf(byte, small), &count, &from) == nil);	// the next one is whole
	Check(count == 2 && memcmp(small, "ok", 2) == 0);

	byteArray tooLarge = byteArrayNew(Memory(), 70000);  // more than a UDP datagram carries
	Check(net.SendTo(a, byteArrayView(tooLarge), LocalOf(b)) == net.ErrMessageTooLong);
	byteArrayDelete(Memory(), &tooLarge);
	net.DeleteSocket(&a);
	net.DeleteSocket(&b);
}

Test(cframework/network/net, AReceiveTimesOut) {
	SocketRef socket = Bound(net.Udp, net.LoopbackAddress(net.IPv4, 0));
	net.SetTimeouts(socket, 50 * chrono.Millisecond, 0);
	byte buffer[16];
	usize count;
	Address from;
	Instant started = chrono.Now();
	Check(net.ReceiveFrom(socket, NewArrayOf(byte, buffer), &count, &from) == errors.Timeout);
	Duration waited = chrono.Since(started);
	Check(waited >= 40 * chrono.Millisecond && waited < 5 * chrono.Second);
	net.DeleteSocket(&socket);
}

Test(cframework/network/net, AConnectedDatagramSocketHearsAClosedPort) {
	SocketRef socket = Bound(net.Udp, net.LoopbackAddress(net.IPv4, 0));
	net.SetTimeouts(socket, 5 * chrono.Second, 5 * chrono.Second);
	Check(net.Connect(socket, net.LoopbackAddress(net.IPv4, ClosedPort(net.Udp))) == nil);
	Check(net.SendString(socket, NewStringOf("anyone?"), nil) == nil);
	byte buffer[16];
	usize count;
	Check(net.Receive(socket, NewArrayOf(byte, buffer), &count) == net.ErrConnectionRefused);
	net.DeleteSocket(&socket);
}

// Windows reports a closed port to any UDP socket unless told not to; a server must not hear of it
Test(cframework/network/net, AnUnconnectedDatagramSocketIgnoresClosedPorts) {
	SocketRef socket = Bound(net.Udp, net.LoopbackAddress(net.IPv4, 0));
	net.SetTimeouts(socket, 200 * chrono.Millisecond, 5 * chrono.Second);
	Check(net.SendStringTo(socket, NewStringOf("anyone?"), net.LoopbackAddress(net.IPv4, ClosedPort(net.Udp))) == nil);
	byte buffer[16];
	usize count;
	Address from;
	Check(net.ReceiveFrom(socket, NewArrayOf(byte, buffer), &count, &from) == errors.Timeout);
	Check(net.SendStringTo(socket, NewStringOf("me"), LocalOf(socket)) == nil);	 // still working
	Check(net.ReceiveFrom(socket, NewArrayOf(byte, buffer), &count, &from) == nil);
	Check(count == 2);
	net.DeleteSocket(&socket);
}

// ~~~~ TCP

enum { streamSize = 4 << 20 };	// more than the OS's buffers, so sending has to wait for the reader

typedef struct {
	Address server;
	error connected;
	error sent;
	usize sentCount;
	error answered;
	byte answer[16];
	usize answerCount;
} Client;
DefineRef(Client);

static byte Pattern(usize i) { return (byte)(i * 7 + i / 251); }

static error RunClient(pointer context) {
	ClientRef client = context;
	SocketRef socket = nil;
	error err = net.NewSocket(Memory(), &socket, net.Tcp, client->server.Family);
	if (err != nil) {
		return err;
	}
	net.SetTimeouts(socket, 10 * chrono.Second, 10 * chrono.Second);
	client->connected = net.Connect(socket, client->server);
	byteArray data = byteArrayNew(Memory(), streamSize);
	for (usize i = 0; i < data.Length; i++) {
		data.Data[i] = Pattern(i);
	}
	if (client->connected == nil) {
		client->sent = net.Send(socket, byteArrayView(data), &client->sentCount);
		client->answered = net.Receive(socket, NewArrayOf(byte, client->answer), &client->answerCount);
	}
	byteArrayDelete(Memory(), &data);
	net.DeleteSocket(&socket);
	return nil;
}

Test(cframework/network/net, AStreamCarriesEverythingSent) {
	SocketRef listener = nil;
	Check(net.Listen(Memory(), net.Tcp, NewStringOf("127.0.0.1:0"), (ListenOptions){}, &listener) == nil);
	net.SetTimeouts(listener, 10 * chrono.Second, 10 * chrono.Second);
	Client client = {.server = LocalOf(listener)};
	ThreadRef thread = threads.New(Memory(), RunClient, &client, (ThreadOptions){.Name = NewStringOf("client")});
	Check(thread != nil);

	SocketRef accepted = nil;
	Address from;
	Check(net.Accept(listener, Memory(), &accepted, &from) == nil);
	Check(from.Family == net.IPv4 && from.Bytes[0] == 127);
	net.SetTimeouts(accepted, 10 * chrono.Second, 10 * chrono.Second);
	Check(net.SetNoDelay(accepted, true) == nil);
	byteArray received = byteArrayNew(Memory(), streamSize);
	usize total = 0;
	while (total < streamSize) {
		usize count = 0;
		error err = net.Receive(accepted, part(received, total, received.Length), &count);
		if (err != nil || count == 0) {
			Check(err == nil);
			break;
		}
		total += count;
	}
	Check(total == streamSize);
	bool same = true;
	for (usize i = 0; i < total; i++) {
		same = same && received.Data[i] == Pattern(i);
	}
	Check(same);
	byteArrayDelete(Memory(), &received);

	usize sent = 0;
	Check(net.SendString(accepted, NewStringOf("thanks"), &sent) == nil);
	Check(sent == 6);
	byte rest[8];
	usize count = 99;
	Check(net.Receive(accepted, NewArrayOf(byte, rest), &count) == nil);	// the client has closed
	Check(count == 0);

	Check(threads.Wait(thread) == nil);
	threads.Delete(&thread);
	Check(client.connected == nil && client.sent == nil && client.sentCount == streamSize);
	Check(client.answered == nil && client.answerCount == 6 && memcmp(client.answer, "thanks", 6) == 0);
	net.DeleteSocket(&accepted);
	net.DeleteSocket(&listener);
}

Test(cframework/network/net, AStreamGoesOverIPv6) {
	if (!HasIPv6()) {
		return;
	}
	SocketRef listener = nil;
	Check(net.Listen(Memory(), net.Tcp, NewStringOf("[::]:0"), (ListenOptions){.Backlog = 16}, &listener) == nil);
	net.SetTimeouts(listener, 10 * chrono.Second, 10 * chrono.Second);
	Client client = {.server = net.LoopbackAddress(net.IPv6, LocalOf(listener).Port)};
	ThreadRef thread = threads.New(Memory(), RunClient, &client, (ThreadOptions){});
	SocketRef accepted = nil;
	Address from;
	Check(net.Accept(listener, Memory(), &accepted, &from) == nil);
	Check(from.Family == net.IPv6 && from.Bytes[15] == 1);
	net.SetTimeouts(accepted, 10 * chrono.Second, 10 * chrono.Second);
	byteArray received = byteArrayNew(Memory(), 64 * 1024);
	usize total = 0;
	for (;;) {
		usize count = 0;
		if (net.Receive(accepted, received, &count) != nil || count == 0) {
			break;
		}
		total += count;
		if (total == streamSize) {
			Check(net.SendString(accepted, NewStringOf("ok"), nil) == nil);
		}
	}
	Check(total == streamSize);
	byteArrayDelete(Memory(), &received);
	Check(threads.Wait(thread) == nil);
	threads.Delete(&thread);
	Check(client.connected == nil && client.answerCount == 2);
	net.DeleteSocket(&accepted);
	net.DeleteSocket(&listener);
}

Test(cframework/network/net, ConnectingToAClosedPortIsRefused) {
	SocketRef socket = nil;
	Check(net.NewSocket(Memory(), &socket, net.Tcp, net.IPv4) == nil);
	net.SetTimeouts(socket, 10 * chrono.Second, 10 * chrono.Second);
	Check(net.Connect(socket, net.LoopbackAddress(net.IPv4, ClosedPort(net.Tcp))) == net.ErrConnectionRefused);
	net.DeleteSocket(&socket);
}

Test(cframework/network/net, APortInUseIsReported) {
	SocketRef listener = nil;
	Check(net.Listen(Memory(), net.Tcp, NewStringOf("127.0.0.1:0"), (ListenOptions){}, &listener) == nil);
	SocketRef second = nil;
	Check(net.Listen(Memory(), net.Tcp, strings.Format("{}", FormatAddress(LocalOf(listener))), (ListenOptions){}, &second) == net.ErrAddressInUse);
	Check(second == nil);
	Check(net.NewSocket(Memory(), &second, net.Tcp, net.IPv4) == nil);
	Check(net.Bind(second, LocalOf(listener)) == net.ErrAddressInUse);
	net.DeleteSocket(&second);
	net.DeleteSocket(&listener);

	SocketRef udp = Bound(net.Udp, net.LoopbackAddress(net.IPv4, 0));
	Check(net.NewSocket(Memory(), &second, net.Udp, net.IPv4) == nil);
	Check(net.Bind(second, LocalOf(udp)) == net.ErrAddressInUse);
	net.DeleteSocket(&second);
	net.DeleteSocket(&udp);
}

// the server closes first, so its side of the connection waits in TIME_WAIT; a new listener binds the port anyway
Test(cframework/network/net, AListenerRebindsAtOnce) {
	SocketRef listener = nil;
	Check(net.Listen(Memory(), net.Tcp, NewStringOf("127.0.0.1:0"), (ListenOptions){}, &listener) == nil);
	Address address = LocalOf(listener);
	net.SetTimeouts(listener, 10 * chrono.Second, 10 * chrono.Second);
	SocketRef client = nil;
	Check(net.NewSocket(Memory(), &client, net.Tcp, net.IPv4) == nil);
	net.SetTimeouts(client, 10 * chrono.Second, 10 * chrono.Second);
	Check(net.Connect(client, address) == nil);
	SocketRef accepted = nil;
	Check(net.Accept(listener, Memory(), &accepted, nil) == nil);
	net.DeleteSocket(&accepted);
	byte buffer[4];
	usize count = 99;
	Check(net.Receive(client, NewArrayOf(byte, buffer), &count) == nil && count == 0);
	net.DeleteSocket(&client);
	net.DeleteSocket(&listener);

	SocketRef again = nil;
	Check(net.Listen(Memory(), net.Tcp, strings.Format("{}", FormatAddress(address)), (ListenOptions){}, &again) == nil);
	net.DeleteSocket(&again);
}

// ~~~~ net.Dial and net.Listen

static void Dials(SocketRef listener, string address) {
	SocketRef dialed = nil;
	Check(net.Dial(Memory(), net.Tcp, address, &dialed) == nil && dialed != nil);
	SocketRef accepted = nil;
	Check(net.Accept(listener, Memory(), &accepted, nil) == nil);
	net.DeleteSocket(&accepted);
	net.DeleteSocket(&dialed);
}

Test(cframework/network/net, DialReachesWhatListenOpened) {
	SocketRef listener = nil;
	Check(net.Listen(Memory(), net.Tcp, NewStringOf(":0"), (ListenOptions){}, &listener) == nil);	// every interface
	net.SetTimeouts(listener, 10 * chrono.Second, 10 * chrono.Second);
	uint64 port = LocalOf(listener).Port;
	Dials(listener, strings.Format("127.0.0.1:{}", FormatUint(port)));
	Dials(listener, strings.Format(":{}", FormatUint(port)));		   // this machine
	Dials(listener, strings.Format("localhost:{}", FormatUint(port)));  // a name, through dns.Lookup
	if (HasIPv6()) {
		Dials(listener, strings.Format("[::1]:{}", FormatUint(port)));
	}
	net.DeleteSocket(&listener);

	SocketRef udp = nil;
	Check(net.Listen(Memory(), net.Udp, NewStringOf("127.0.0.1:0"), (ListenOptions){}, &udp) == nil);  // bound, ready to receive
	Check(LocalOf(udp).Port != 0);
	net.DeleteSocket(&udp);
}

Test(cframework/network/net, DialAndListenSayWhatIsWrong) {
	SocketRef socket = nil;
	Check(net.Dial(Memory(), net.Tcp, NewStringOf("relay.example.com"), &socket) == strconv.ErrSyntax);  // no port
	Check(net.Dial(Memory(), net.Tcp, NewStringOf("127.0.0.1:99999"), &socket) == strconv.ErrSyntax);
	Check(net.Dial(Memory(), net.Tcp, NewStringOf("300.1.2.3:80"), &socket) == strconv.ErrSyntax);  // an address, not a name
	Check(net.Listen(Memory(), net.Tcp, NewStringOf("[::1"), (ListenOptions){}, &socket) == strconv.ErrSyntax);
	Check(socket == nil);
	string closed = strings.Format("127.0.0.1:{}", FormatUint(ClosedPort(net.Tcp)));
	Check(net.Dial(Memory(), net.Tcp, closed, &socket) == net.ErrConnectionRefused && socket == nil);
}

// ~~~~ ownership

Test(cframework/network/net, AnArenaClosesItsSockets) {
	ArenaRef arena = memory.NewArena(Memory());
	SocketRef socket = nil;
	Check(net.NewSocket(memory.ArenaAllocator(arena), &socket, net.Udp, net.IPv4) == nil);
	Check(net.Bind(socket, net.LoopbackAddress(net.IPv4, 0)) == nil);
	Address address = LocalOf(socket);
	memory.DeleteArena(&arena);

	SocketRef same = Bound(net.Udp, address);	 // the port is free again
	net.DeleteSocket(&same);
}

// ~~~~ options

Test(cframework/network/net, OptionsAreTaken) {
	SocketRef udp = Bound(net.Udp, net.AnyAddress(net.IPv4, 0));
	Check(net.SetBroadcast(udp, true) == nil);
	Check(net.SetBufferSizes(udp, 256 * 1024, 0) == nil);
	Check(net.SetBufferSizes(udp, 0, 128 * 1024) == nil);
	Check(net.SetHopLimit(udp, 4) == nil);
	Check(net.SetDoNotFragment(udp, true) == nil);
	Check(net.SetDoNotFragment(udp, false) == nil);
	Check(net.SetMulticast(udp, 0, 2, false) == nil);
	net.DeleteSocket(&udp);

	SocketRef tcp = nil;
	Check(net.NewSocket(Memory(), &tcp, net.Tcp, net.IPv4) == nil);
	Check(net.SetNoDelay(tcp, true) == nil);
	Check(net.SetKeepAlive(tcp, 30 * chrono.Second, 5 * chrono.Second, 4) == nil);
	Check(net.SetKeepAlive(tcp, 0, 0, 0) == nil);
	Check(net.SetHopLimit(tcp, 64) == nil);
	net.DeleteSocket(&tcp);

	if (HasIPv6()) {
		SocketRef v6 = Bound(net.Udp, net.AnyAddress(net.IPv6, 0));
		Check(net.SetHopLimit(v6, 4) == nil);
		Check(net.SetDoNotFragment(v6, true) == nil);
		error multicast = net.SetMulticast(v6, 0, 1, true);
		Check(multicast == nil || (multicast == errors.System && Emulated()));	// qemu 11.1 has no IPV6_MULTICAST_IF
		net.DeleteSocket(&v6);
	}
}

// a machine without a network may have no route for multicast, so joining may fail; leaving what was joined may not
Test(cframework/network/net, AGroupJoinedCanBeLeft) {
	SocketRef socket = Bound(net.Udp, net.AnyAddress(net.IPv4, 0));
	Address group = Parsed("239.255.255.250");	// SSDP's, which UPnP discovery uses
	if (net.JoinGroup(socket, group, 0) == nil) {
		Check(net.LeaveGroup(socket, group, 0) == nil);
	}
	net.DeleteSocket(&socket);
}

// ~~~~ interfaces

Test(cframework/network/net, InterfacesIncludeLoopback) {
	NetworkInterfaceListing listing;
	Check(net.ReadInterfaces(Memory(), &listing) == nil);
	Check(listing.Interfaces.Length > 0);
	bool loopbackFound = false;
	for (usize i = 0; i < listing.Interfaces.Length; i++) {
		NetworkInterface interfaceFound = listing.Interfaces.Data[i];
		Check(interfaceFound.Name.Length > 0);
		Check(i == 0 || listing.Interfaces.Data[i - 1].Index <= interfaceFound.Index);
		for (usize a = 0; a < interfaceFound.Addresses.Length; a++) {
			InterfaceAddress address = interfaceFound.Addresses.Data[a];
			Check(address.Address.Port == 0);
			Check(address.PrefixLength <= (address.Address.Family == net.IPv4 ? 32 : 128));
			if (address.Address.Family == net.IPv4 && address.Address.Bytes[0] == 127) {
				loopbackFound = loopbackFound || (interfaceFound.Loopback && address.PrefixLength == 8);
			}
		}
		if (interfaceFound.Loopback) {
			Check(interfaceFound.HardwareAddressLength == 0);

			// its name finds it again, as an IPv6 scope
			StringBuilder text = strings.NewBuilder(Memory(), (StringBuilderOptions){});
			strings.AppendFormat(&text, "[fe80::1%{}]:80", FormatString(interfaceFound.Name));
			Address scoped;
			Check(net.ParseAddress(strings.Text(&text), &scoped) == nil);
			Check(scoped.Scope == interfaceFound.Index);
			strings.DeleteBuilder(&text);
		}
	}
	Check(loopbackFound);
	net.DeleteInterfaceListing(&listing);
	Check(listing.Interfaces.Length == 0);
}
