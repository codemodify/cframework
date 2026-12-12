#ifndef cframework_network_net_h
#define cframework_network_net_h

//
// cframework/network/net: UDP and TCP sockets over IPv4 and IPv6, addresses, the machine's network interfaces.
// design.md section 12 ("Sockets"); under-the-hood.md section 14.
//
//		Address relay;
//		error err = net.ParseAddress(NewStringOf("192.0.2.1:5959"), &relay);
//		SocketRef socket;
//		err = net.NewSocket(allocator, &socket, net.Udp, net.IPv6);	// an IPv6 socket reaches IPv4 too
//		net.SetTimeouts(socket, 5 * chrono.Second, 5 * chrono.Second);
//		err = net.SendTo(socket, packet, relay);
//		Address from;
//		usize count;
//		err = net.ReceiveFrom(socket, buffer, &count, &from);			// errors.Timeout after 5 seconds of nothing
//		net.DeleteSocket(&socket);
//
//		SocketRef relay;
//		err = net.Dial(allocator, net.Tcp, NewStringOf("relay.example.com:5959"), &relay);	// TCP, as Go's net.Dial
//		SocketRef listener;
//		err = net.Listen(allocator, net.Tcp, NewStringOf(":5959"), (ListenOptions){}, &listener);
//
// Every socket is non-blocking underneath. On a plain thread a call waits for the OS, as long as the socket's
// timeouts allow. On a thread running an event loop it returns net.ErrWouldBlock instead, and the socket's watch
// (NewSocketWatch) says when to try again; inside a task it will suspend the task (design.md section 12, models A
// and B). One thread may receive while another sends on the same socket.
//

#include <cframework/chrono>
#include <cframework/concurrency/eventloop>
#include <cframework/memory>
#include <cframework/strings>
#include <cframework/types>

cframeworkDeclarePackageError(net, ErrAddressInUse);		   // another socket has this address and port
cframeworkDeclarePackageError(net, ErrAddressNotAvailable);  // this machine has no such address to bind to
cframeworkDeclarePackageError(net, ErrConnectionRefused);	// nothing listens there; for connected UDP, the port is closed
cframeworkDeclarePackageError(net, ErrConnectionReset);		// the connection is gone: reset, or closed while sending
cframeworkDeclarePackageError(net, ErrHostUnreachable);
cframeworkDeclarePackageError(net, ErrNetworkUnreachable);
cframeworkDeclarePackageError(net, ErrWouldBlock);	   // event-loop code: the socket's watch says when to try again
cframeworkDeclarePackageError(net, ErrMessageTooLong);  // a datagram larger than the buffer (it is dropped), or than UDP carries

// ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~
// Addresses: plain values, copied and compared freely; nothing allocated, no OS structure shows

typedef enum : uint8 {
	cframework_net_NoAddress,  // the zero value: no address
	cframework_net_IPv4,
	cframework_net_IPv6,
} AddressFamily;

typedef struct {
	AddressFamily Family;
	uint16 Port;
	uint32 Scope;	 // an IPv6 link-local address's interface index (fe80::1%eth0); 0 otherwise
	byte Bytes[16];	 // in network order; IPv4 uses the first 4
} Address;
DefineRef(Address);
DefineArray(Address);

// "192.0.2.1:5959", "[2001:db8::1]:5959", "[fe80::1%eth0]:5959"; without a port ("192.0.2.1", "2001:db8::1")
// the port is 0. Names are not looked up: "example.com" is strconv.ErrSyntax. An unknown interface name is errors.NotFound.
[[nodiscard]] error cframework_net_ParseAddress(string text, AddressRef address);

void cframeworkFormatAddressWrite(StringBuilderRef builder, FormatValueRefMC value, AllocationSiteRefMC site);

// "192.0.2.1:5959", "[2001:db8::1]:5959" (RFC 5952's shortest form); with port 0, the address alone, which
// ParseAddress reads back. For StringBuilderFormat.
#define FormatAddress(address) cframeworkFormatWith(cframeworkFormatAddressWrite, 0, (Address[]){(address)})

bool cframework_net_AddressEqual(Address a, Address b);  // family, bytes, port and scope

// for the DNS block: the OS's IPv4 or IPv6 socket address as an Address; an IPv4-mapped IPv6 address is IPv4
Address cframeworkAddressOfNative(void const* native);

Address cframework_net_AnyAddress(AddressFamily family, uint16 port);		// 0.0.0.0 or ::, to bind on every interface
Address cframework_net_LoopbackAddress(AddressFamily family, uint16 port);	// 127.0.0.1 or ::1

// ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~
// Sockets
//
// An IPv6 socket is dual-stack wherever the OS allows: it sends to and hears from IPv4 addresses too, and those come
// back as IPv4 addresses, not as ::ffff:192.0.2.1. Sockets are never inherited by programs this one starts, and
// writing to a closed connection is net.ErrConnectionReset, never a signal that ends the process.

typedef enum : uint8 {
	cframework_net_Udp,
	cframework_net_Tcp,
} SocketKind;

typedef struct Socket Socket;  // contents private to the implementation
DefineRef(Socket);

// on success `socket` is set; on an error it is nil. errors.NotSupported: the machine has no IPv6.
[[nodiscard]] error cframework_net_NewSocket(AllocatorRef allocator, SocketRefRef socket, SocketKind kind, AddressFamily family);

// closes it, frees it, sets the reference to nil; usable with Deferred. From an arena, the arena closes it too, and
// deletes its watch. A socket with a watch panics here: delete the watch first.
void cframework_net_DeleteSocket(SocketRefRef socket);

// how long a call on a plain thread or in a task waits for the socket to make progress; 0 (the start) means
// forever. Receiving and accepting use the first, sending and connecting the second. Event-loop code uses timers.
// Set before the socket is shared between threads.
void cframework_net_SetTimeouts(SocketRef socket, Duration receive, Duration send);

// before listening or receiving; port 0 lets the OS choose, which SocketLocalAddress then tells. TCP sockets can
// bind again at once to a port whose last connections are still closing.
[[nodiscard]] error cframework_net_Bind(SocketRef socket, Address address);

// TCP: connects. UDP: sends to that address from then on, and hears only from it. In event-loop code a TCP
// connection is started and net.ErrWouldBlock returned; once the watch says eventloop.ReadyToWrite, a second SocketConnect gives
// the outcome: nil, the connection's error, or net.ErrWouldBlock again while it is still going.
[[nodiscard]] error cframework_net_Connect(SocketRef socket, Address address);

typedef struct {
	usize Backlog;	// TCP: connections the OS holds until they are accepted; 0: the OS's usual
} ListenOptions;	// the zero value means all defaults

// Go's net.Listen: a socket bound to `address` and, for TCP, listening, in one call. "192.0.2.1:5959",
// "[2001:db8::1]:5959", ":5959" for every interface (IPv4 and IPv6 where the machine has it), or a name, looked up
// with dns.Lookup, whose first address is taken; port 0 lets the OS choose, which net.LocalAddress then tells. On
// success `socket` is set; on an error it is nil: strconv.ErrSyntax for text that is not "host:port",
// net.ErrAddressInUse, dns.ErrNoSuchHost and the rest.
[[nodiscard]] error cframework_net_Listen(AllocatorRef allocator, SocketKind kind, string address, ListenOptions options, SocketRefRef socket);

// Go's net.Dial: a socket connected to `address`, "host:port", in one call. A name is looked up with dns.Lookup
// and its addresses are tried in order; ":5959" is this machine. On a plain thread it waits, in a task the task
// waits; event-loop code uses net.NewSocket and net.Connect. On an error `socket` is nil, and the error is the
// last address's: net.ErrConnectionRefused, errors.Timeout, dns.ErrNoSuchHost, strconv.ErrSyntax and the rest.
[[nodiscard]] error cframework_net_Dial(AllocatorRef allocator, SocketKind kind, string address, SocketRefRef socket);

// for net.Listen: a bound TCP socket starts listening
[[nodiscard]] error cframeworkSocketListen(SocketRef socket, usize backlog);

// TCP: the next connection, as a socket from `allocator`; `from` (optional) says who it came from
[[nodiscard]] error cframework_net_Accept(SocketRef listener, AllocatorRef allocator, SocketRefRef accepted, AddressRef from);

// TCP, or connected UDP. On a plain thread and in a task it sends all of it or returns an error; only event-loop
// code gets a part, with net.ErrWouldBlock. `sent` (optional) says how much went.
[[nodiscard]] error cframework_net_Send(SocketRef socket, byteArrayMC data, usizeRef sent);
[[nodiscard]] static inline error cframework_net_SendString(SocketRef socket, string text, usizeRef sent) {
	return cframework_net_Send(socket, BytesOfString(text), sent);
}

// what is there, up to the length of `into`: TCP gives what has arrived, `count` 0 meaning the other side closed;
// UDP gives one whole datagram
[[nodiscard]] error cframework_net_Receive(SocketRef socket, byteArray into, usizeRef count);

// UDP: one datagram, whole or not at all
[[nodiscard]] error cframework_net_SendTo(SocketRef socket, byteArrayMC data, Address to);
[[nodiscard]] static inline error cframework_net_SendStringTo(SocketRef socket, string text, Address to) {
	return cframework_net_SendTo(socket, BytesOfString(text), to);
}

// UDP: one datagram and who sent it. A datagram longer than `into` is dropped and reported: net.ErrMessageTooLong.
[[nodiscard]] error cframework_net_ReceiveFrom(SocketRef socket, byteArray into, usizeRef count, AddressRef from);

// the address and port the socket is bound to
[[nodiscard]] error cframework_net_LocalAddress(SocketRef socket, AddressRef address);

// ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~
// Watches: what an event loop tells a socket's code. Level-triggered, as select() and poll() are: the code is told
// again while the socket stays ready.
//
//		SocketWatchRef watch = net.NewWatch(loop, socket, eventloop.ReadyToRead, OnPacket, session);
//		...
//		static void OnPacket(pointer context, Readiness ready) {
//			while (net.ReceiveFrom(session->Socket, buffer, &count, &from) == nil) { ... }	// to net.ErrWouldBlock
//		}

typedef ReadyWatch SocketWatch;
DefineRef(SocketWatch);

// one watch per socket, on the loop of the thread that uses the socket; nil: out of memory or OS resources
SocketWatchRef cframework_net_NewWatch(EventLoopRef loop, SocketRef socket, Readiness wanted, ReadyCode code, pointer context);

// what it waits for from now on: eventloop.ReadyToWrite added while a send is held up, 0 for nothing at all
void cframework_net_ChangeWatch(SocketWatchRef watch, Readiness wanted);

void cframework_net_DeleteWatch(SocketWatchRefRef watch);  // also inside its own callback; usable with Deferred

// ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~
// Socket options: the few that programs need, each with its own types

[[nodiscard]] error cframework_net_SetBroadcast(SocketRef socket, bool allowed);	// UDP: may send to broadcast addresses

// the OS's buffers, in bytes; 0 leaves one as it is. The OS may round them or cap them.
[[nodiscard]] error cframework_net_SetBufferSizes(SocketRef socket, usize receive, usize send);

[[nodiscard]] error cframework_net_SetNoDelay(SocketRef socket, bool noDelay);	 // TCP: small writes go out at once

// TCP: after `idle` without traffic, probes every `interval`; the connection is reset after `count` unanswered.
// idle 0 turns probing off.
[[nodiscard]] error cframework_net_SetKeepAlive(SocketRef socket, Duration idle, Duration interval, uint32 count);

[[nodiscard]] error cframework_net_SetHopLimit(SocketRef socket, uint8 hops);	// IPv4's TTL, IPv6's hop limit

// IPv4 and IPv6: never fragment what is sent; a datagram too large for the path fails instead (path MTU discovery)
[[nodiscard]] error cframework_net_SetDoNotFragment(SocketRef socket, bool doNotFragment);

// UDP multicast: hear a group's datagrams on an interface (its index; 0 lets the OS choose)
[[nodiscard]] error cframework_net_JoinGroup(SocketRef socket, Address group, uint32 interfaceIndex);
[[nodiscard]] error cframework_net_LeaveGroup(SocketRef socket, Address group, uint32 interfaceIndex);

// UDP multicast sent from this socket: through which interface (0: the OS's choice), how far, and whether this
// machine hears its own
[[nodiscard]] error cframework_net_SetMulticast(SocketRef socket, uint32 interfaceIndex, uint8 hops, bool loopback);

// ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~
// Network interfaces

typedef struct {
	Address Address;	 // port 0
	uint8 PrefixLength;	 // the network's size: 24 for 192.0.2.1/24
} InterfaceAddress;
DefineArray(InterfaceAddress);

typedef struct {
	string Name;			   // "eth0", "en0"; on Windows the name the user sees, "Ethernet"
	uint32 Index;			   // as in an IPv6 scope and SocketJoinGroup
	bool Up;				   // up and running
	bool Loopback;
	uint32 Mtu;				   // the largest packet it sends, in bytes
	byte HardwareAddress[8];   // the MAC address: its first HardwareAddressLength bytes; none for loopback
	uint8 HardwareAddressLength;
	InterfaceAddressArrayMC Addresses;
} NetworkInterface;
DefineArray(NetworkInterface);

typedef struct {
	NetworkInterfaceList Interfaces;  // sorted by index
	InterfaceAddressList addresses;	  // every interface's addresses, which each one's Addresses shows a part of
	charList names;					  // the names' bytes
} NetworkInterfaceListing;
DefineRef(NetworkInterfaceListing);

// every interface, up or down, with its addresses. Free with DeleteNetworkInterfaceListing.
[[nodiscard]] error cframework_net_ReadInterfaces(AllocatorRef allocator, NetworkInterfaceListingRef listing);
void cframework_net_DeleteInterfaceListing(NetworkInterfaceListingRef listing);	 // usable with Deferred

// ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~
// The package: cframework_net_<Name> above is called or read as net.<Name>. The table is constant, so an
// optimised build calls the functions directly and folds the constants.

typedef struct {
	typeof(cframework_net_ParseAddress)* ParseAddress cframeworkMustUse;
	typeof(cframework_net_AddressEqual)* AddressEqual;
	typeof(cframework_net_AnyAddress)* AnyAddress;
	typeof(cframework_net_LoopbackAddress)* LoopbackAddress;
	typeof(cframework_net_NewSocket)* NewSocket cframeworkMustUse;
	typeof(cframework_net_DeleteSocket)* DeleteSocket;
	typeof(cframework_net_SetTimeouts)* SetTimeouts;
	typeof(cframework_net_Bind)* Bind cframeworkMustUse;
	typeof(cframework_net_Connect)* Connect cframeworkMustUse;
	typeof(cframework_net_Listen)* Listen cframeworkMustUse;
	typeof(cframework_net_Dial)* Dial cframeworkMustUse;
	typeof(cframework_net_Accept)* Accept cframeworkMustUse;
	typeof(cframework_net_Send)* Send cframeworkMustUse;
	typeof(cframework_net_SendString)* SendString cframeworkMustUse;
	typeof(cframework_net_Receive)* Receive cframeworkMustUse;
	typeof(cframework_net_SendTo)* SendTo cframeworkMustUse;
	typeof(cframework_net_SendStringTo)* SendStringTo cframeworkMustUse;
	typeof(cframework_net_ReceiveFrom)* ReceiveFrom cframeworkMustUse;
	typeof(cframework_net_LocalAddress)* LocalAddress cframeworkMustUse;
	typeof(cframework_net_NewWatch)* NewWatch;
	typeof(cframework_net_ChangeWatch)* ChangeWatch;
	typeof(cframework_net_DeleteWatch)* DeleteWatch;
	typeof(cframework_net_SetBroadcast)* SetBroadcast cframeworkMustUse;
	typeof(cframework_net_SetBufferSizes)* SetBufferSizes cframeworkMustUse;
	typeof(cframework_net_SetNoDelay)* SetNoDelay cframeworkMustUse;
	typeof(cframework_net_SetKeepAlive)* SetKeepAlive cframeworkMustUse;
	typeof(cframework_net_SetHopLimit)* SetHopLimit cframeworkMustUse;
	typeof(cframework_net_SetDoNotFragment)* SetDoNotFragment cframeworkMustUse;
	typeof(cframework_net_JoinGroup)* JoinGroup cframeworkMustUse;
	typeof(cframework_net_LeaveGroup)* LeaveGroup cframeworkMustUse;
	typeof(cframework_net_SetMulticast)* SetMulticast cframeworkMustUse;
	typeof(cframework_net_ReadInterfaces)* ReadInterfaces cframeworkMustUse;
	typeof(cframework_net_DeleteInterfaceListing)* DeleteInterfaceListing;
	AddressFamily NoAddress;
	AddressFamily IPv4;
	AddressFamily IPv6;
	SocketKind Udp;
	SocketKind Tcp;
	error ErrAddressInUse;
	error ErrAddressNotAvailable;
	error ErrConnectionRefused;
	error ErrConnectionReset;
	error ErrHostUnreachable;
	error ErrNetworkUnreachable;
	error ErrWouldBlock;
	error ErrMessageTooLong;
} cframeworkNetPackage;

[[maybe_unused]] static cframeworkNetPackage const net = {
	.ParseAddress = cframework_net_ParseAddress,
	.AddressEqual = cframework_net_AddressEqual,
	.AnyAddress = cframework_net_AnyAddress,
	.LoopbackAddress = cframework_net_LoopbackAddress,
	.NewSocket = cframework_net_NewSocket,
	.DeleteSocket = cframework_net_DeleteSocket,
	.SetTimeouts = cframework_net_SetTimeouts,
	.Bind = cframework_net_Bind,
	.Connect = cframework_net_Connect,
	.Listen = cframework_net_Listen,
	.Dial = cframework_net_Dial,
	.Accept = cframework_net_Accept,
	.Send = cframework_net_Send,
	.SendString = cframework_net_SendString,
	.Receive = cframework_net_Receive,
	.SendTo = cframework_net_SendTo,
	.SendStringTo = cframework_net_SendStringTo,
	.ReceiveFrom = cframework_net_ReceiveFrom,
	.LocalAddress = cframework_net_LocalAddress,
	.NewWatch = cframework_net_NewWatch,
	.ChangeWatch = cframework_net_ChangeWatch,
	.DeleteWatch = cframework_net_DeleteWatch,
	.SetBroadcast = cframework_net_SetBroadcast,
	.SetBufferSizes = cframework_net_SetBufferSizes,
	.SetNoDelay = cframework_net_SetNoDelay,
	.SetKeepAlive = cframework_net_SetKeepAlive,
	.SetHopLimit = cframework_net_SetHopLimit,
	.SetDoNotFragment = cframework_net_SetDoNotFragment,
	.JoinGroup = cframework_net_JoinGroup,
	.LeaveGroup = cframework_net_LeaveGroup,
	.SetMulticast = cframework_net_SetMulticast,
	.ReadInterfaces = cframework_net_ReadInterfaces,
	.DeleteInterfaceListing = cframework_net_DeleteInterfaceListing,
	.NoAddress = cframework_net_NoAddress,
	.IPv4 = cframework_net_IPv4,
	.IPv6 = cframework_net_IPv6,
	.Udp = cframework_net_Udp,
	.Tcp = cframework_net_Tcp,
	.ErrAddressInUse = &cframework_net_ErrAddressInUse,
	.ErrAddressNotAvailable = &cframework_net_ErrAddressNotAvailable,
	.ErrConnectionRefused = &cframework_net_ErrConnectionRefused,
	.ErrConnectionReset = &cframework_net_ErrConnectionReset,
	.ErrHostUnreachable = &cframework_net_ErrHostUnreachable,
	.ErrNetworkUnreachable = &cframework_net_ErrNetworkUnreachable,
	.ErrWouldBlock = &cframework_net_ErrWouldBlock,
	.ErrMessageTooLong = &cframework_net_ErrMessageTooLong,
};

#endif
