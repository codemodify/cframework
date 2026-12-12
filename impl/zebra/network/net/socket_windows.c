#define WIN32_LEAN_AND_MEAN
#define UNICODE

#include <cframework/chrono>
#include <cframework/concurrency/locks>
#include <cframework/memory>
#include <cframework/network/net>

#if defined(cframework_os_windows)

// winsock2.h comes before windows.h
#include <winsock2.h>
#include <ws2tcpip.h>
#include <iphlpapi.h>  // GetAdaptersAddresses, and the interface alias calls of netioapi.h
#include <mswsock.h>   // SIO_UDP_CONNRESET
#include <windows.h>

#include <limits.h>

// Winsock is started once, by the first socket, and never stopped: it lives as long as the process. Sockets are
// made non-inheritable (WSA_FLAG_NO_HANDLE_INHERIT) and overlapped, as the event loop's readiness interface will
// want them, then switched to non-blocking. A call that would block waits in select() on that one socket, which,
// unlike WSAPoll, reports a failed connection; one socket in an fd_set has no limit to meet.
//
// Windows' SO_REUSEADDR would let another socket take over a port in use, so it is never set; every socket gets
// SO_EXCLUSIVEADDRUSE instead. Windows reports an ICMP "port unreachable" as a reset of the next receive on any UDP
// socket, which would break a server whenever one peer goes away; that is turned off (SIO_UDP_CONNRESET), and turned
// back on only for a connected UDP socket, which unix also tells.

enum {
	largestCall = INT_MAX,	// send and recv take an int
	adapterBuffer = 16 * 1024,
	adapterAttempts = 4,
};

struct Socket {
	SOCKET handle;
	SocketKind kind;
	AddressFamily family;
	Duration receiveTimeout;
	Duration sendTimeout;
	AllocatorRef allocator;
	pointer cleanup;
	ReadyWatchRef watch;  // set and cleared by the event loop
	bool connecting;	  // a connection started in event-loop code, not yet known to be done
};

static Once winsockReady;

static error startWinsock(void) {
	WSADATA data;
	return WSAStartup(MAKEWORD(2, 2), &data) == 0 ? nil : errors.NotSupported;
}

static error socketError(int code) {
	switch (code) {
	case WSAEADDRINUSE:
		return net.ErrAddressInUse;
	case WSAEADDRNOTAVAIL:
		return net.ErrAddressNotAvailable;
	case WSAECONNREFUSED:
		return net.ErrConnectionRefused;
	case WSAECONNRESET:
	case WSAECONNABORTED:
	case WSAENETRESET:
	case WSAENOTCONN:
	case WSAESHUTDOWN:
		return net.ErrConnectionReset;
	case WSAEHOSTUNREACH:
	case WSAEHOSTDOWN:
		return net.ErrHostUnreachable;
	case WSAENETUNREACH:
	case WSAENETDOWN:
		return net.ErrNetworkUnreachable;
	case WSAEMSGSIZE:
		return net.ErrMessageTooLong;
	case WSAETIMEDOUT:
		return errors.Timeout;
	case WSAEACCES:
		return errors.PermissionDenied;
	case WSAEAFNOSUPPORT:
	case WSAEPFNOSUPPORT:
	case WSAEPROTONOSUPPORT:
		return errors.NotSupported;
	case WSAENOBUFS:
	case WSA_NOT_ENOUGH_MEMORY:
		return errors.OutOfMemory;
	default:
		return errors.System;
	}
}

static error lastError(void) { return socketError(WSAGetLastError()); }

// waits until the socket can be read or written, or `timeout` passes; 0 waits for ever. A failed connection shows
// in the exceptions set; the call that follows reports it.
static error waitFor(SOCKET handle, bool writing, Duration timeout) {
	if (cframeworkCurrentTask() != nil) {	// a task on a loop waits as a plain thread does, suspending only itself
		uint8 wanted = writing ? eventloop.ReadyToWrite : eventloop.ReadyToRead;
		return cframeworkTaskHooksInstalled()->waitReady((uintptr)handle, wanted, timeout, timeout == 0);
	}
	if (cframeworkInsideEventLoop()) {
		return net.ErrWouldBlock;  // the socket's watch says when to try again
	}
	fd_set ready;
	fd_set failed;
	FD_ZERO(&ready);
	FD_ZERO(&failed);
	FD_SET(handle, &ready);
	FD_SET(handle, &failed);
	struct timeval limit;
	if (timeout > 0) {
		Duration microseconds = (timeout + 999) / 1000;
		Duration whole = microseconds / 1000000;
		limit.tv_sec = whole > LONG_MAX ? LONG_MAX : (long)whole;
		limit.tv_usec = (long)(microseconds % 1000000);
	}
	int count = select(0, writing ? nil : &ready, writing ? &ready : nil, &failed, timeout > 0 ? &limit : nil);
	if (count == 0) {
		return errors.Timeout;
	}
	return count > 0 ? nil : lastError();
}

static int setDword(SOCKET handle, int level, int name, DWORD value) {
	return setsockopt(handle, level, name, (char const*)&value, sizeof(value));
}

static error optionResult(int result) { return result == 0 ? nil : lastError(); }

static error reportUnreachable(SOCKET handle, bool report) {
	BOOL on = report;
	DWORD returned = 0;
	if (WSAIoctl(handle, SIO_UDP_CONNRESET, &on, sizeof(on), nil, 0, &returned, nil, nil) != 0) {
		return lastError();
	}
	return nil;
}

// ~~~~ addresses as the OS has them

typedef union {
	struct sockaddr any;
	struct sockaddr_in v4;
	struct sockaddr_in6 v6;
	struct sockaddr_storage storage;
} NativeAddress;

// on an IPv6 socket an IPv4 address goes as ::ffff:a.b.c.d, which the dual-stack socket sends as IPv4
static int nativeAddress(AddressFamily socketFamily, Address address, NativeAddress* native) {
	Ensure(address.Family == net.IPv4 || address.Family == net.IPv6);
	Ensure(socketFamily == net.IPv6 || address.Family == net.IPv4);	// an IPv4 socket cannot reach IPv6
	memset(native, 0, sizeof(*native));
	if (socketFamily == net.IPv4) {
		native->v4.sin_family = AF_INET;
		native->v4.sin_port = htons(address.Port);
		memcpy(&native->v4.sin_addr, address.Bytes, 4);
		return sizeof(native->v4);
	}
	native->v6.sin6_family = AF_INET6;
	native->v6.sin6_port = htons(address.Port);
	if (address.Family == net.IPv4) {
		native->v6.sin6_addr.s6_addr[10] = 0xFF;
		native->v6.sin6_addr.s6_addr[11] = 0xFF;
		memcpy(native->v6.sin6_addr.s6_addr + 12, address.Bytes, 4);
	} else {
		memcpy(native->v6.sin6_addr.s6_addr, address.Bytes, 16);
		native->v6.sin6_scope_id = address.Scope;
	}
	return sizeof(native->v6);
}

static bool isMapped(byte const bytes[16]) {
	static byte const prefix[12] = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0xFF, 0xFF};
	return memcmp(bytes, prefix, sizeof(prefix)) == 0;
}

static Address addressOf(struct sockaddr const* native) {
	Address address = {};
	if (native->sa_family == AF_INET) {
		struct sockaddr_in const* v4 = (struct sockaddr_in const*)native;
		address.Family = net.IPv4;
		address.Port = ntohs(v4->sin_port);
		memcpy(address.Bytes, &v4->sin_addr, 4);
	} else if (native->sa_family == AF_INET6) {
		struct sockaddr_in6 const* v6 = (struct sockaddr_in6 const*)native;
		address.Port = ntohs(v6->sin6_port);
		if (isMapped(v6->sin6_addr.s6_addr)) {
			address.Family = net.IPv4;
			memcpy(address.Bytes, v6->sin6_addr.s6_addr + 12, 4);
		} else {
			address.Family = net.IPv6;
			memcpy(address.Bytes, v6->sin6_addr.s6_addr, 16);
			address.Scope = v6->sin6_scope_id;
		}
	}
	return address;
}

Address cframeworkAddressOfNative(void const* native) { return addressOf(native); }

// ~~~~ sockets

static void socketCleanup(pointer object) {
	SocketRef socket = object;
	cframeworkDeleteReadyWatch(&socket->watch);
	closesocket(socket->handle);
}

// what every new socket gets, made or accepted
static error prepare(SOCKET handle, SocketKind kind, AddressFamily family, bool accepted) {
	u_long nonBlocking = 1;
	if (ioctlsocket(handle, FIONBIO, &nonBlocking) != 0) {
		return lastError();
	}
	if (accepted) {
		// accept's sockets do not take WSA_FLAG_NO_HANDLE_INHERIT from their listener
		return SetHandleInformation((HANDLE)handle, HANDLE_FLAG_INHERIT, 0) ? nil : errors.System;
	}
	if (family == net.IPv6 && setDword(handle, IPPROTO_IPV6, IPV6_V6ONLY, 0) != 0) {
		return lastError();
	}
	if (setDword(handle, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, 1) != 0) {
		return lastError();
	}
	return kind == net.Udp ? reportUnreachable(handle, false) : nil;
}

static error newRecord(AllocatorRef allocator, SocketRefRef record, SocketKind kind, AddressFamily family) {
	SocketRef made = cframeworkAllocate(allocator, 1, sizeof(Socket), alignof(Socket), cframeworkAllocationHere);
	if (made == nil) {
		return errors.OutOfMemory;
	}
	made->handle = INVALID_SOCKET;
	made->kind = kind;
	made->family = family;
	made->allocator = allocator;
	*record = made;
	return nil;
}

// takes the handle in, or closes it and frees the record
static error finish(SocketRef made, SOCKET handle, bool accepted, SocketRefRef result) {
	made->handle = handle;
	error err = prepare(handle, made->kind, made->family, accepted);
	if (err == nil && memory.AddCleanup(made->allocator, socketCleanup, made, &made->cleanup) != nil) {
		err = errors.OutOfMemory;
	}
	if (err != nil) {
		closesocket(handle);
		cframeworkFree(made->allocator, made, 1, sizeof(Socket), alignof(Socket), cframeworkAllocationHere);
		return err;
	}
	*result = made;
	return nil;
}

error cframework_net_NewSocket(AllocatorRef allocator, SocketRefRef created, SocketKind kind, AddressFamily family) {
	Ensure(allocator != nil);
	Ensure(created != nil);
	Ensure(kind == net.Udp || kind == net.Tcp);
	Ensure(family == net.IPv4 || family == net.IPv6);
	*created = nil;
	error err = locks.RunOnce(&winsockReady, startWinsock);
	if (err != nil) {
		return err;
	}
	SocketRef made = nil;
	err = newRecord(allocator, &made, kind, family);
	if (err != nil) {
		return err;
	}
	SOCKET handle = WSASocketW(family == net.IPv6 ? AF_INET6 : AF_INET, kind == net.Tcp ? SOCK_STREAM : SOCK_DGRAM,
							   kind == net.Tcp ? IPPROTO_TCP : IPPROTO_UDP, nil, 0, WSA_FLAG_OVERLAPPED | WSA_FLAG_NO_HANDLE_INHERIT);
	if (handle == INVALID_SOCKET) {
		err = lastError();
		cframeworkFree(allocator, made, 1, sizeof(Socket), alignof(Socket), cframeworkAllocationHere);
		return err;
	}
	return finish(made, handle, false, created);
}

void cframework_net_DeleteSocket(SocketRefRef socket) {
	Ensure(socket != nil);
	SocketRef deleting = *socket;
	if (deleting == nil) {
		return;
	}
	if (deleting->watch != nil) {
		Panic("deleting a socket that is watched: delete its watch first");
	}
	closesocket(deleting->handle);
	memory.RemoveCleanup(deleting->allocator, deleting->cleanup);
	cframeworkFree(deleting->allocator, deleting, 1, sizeof(Socket), alignof(Socket), cframeworkAllocationHere);
	*socket = nil;
}

void cframework_net_SetTimeouts(SocketRef socket, Duration receive, Duration send) {
	Ensure(socket != nil);
	Ensure(receive >= 0 && send >= 0);
	socket->receiveTimeout = receive;
	socket->sendTimeout = send;
}

error cframework_net_Bind(SocketRef socket, Address address) {
	Ensure(socket != nil);
	NativeAddress native;
	int length = nativeAddress(socket->family, address, &native);
	return optionResult(bind(socket->handle, &native.any, length));
}

// how a connection under way stands: nil when it is made, its error, or net.ErrWouldBlock while it goes on
static error connectionOutcome(SocketRef socket) {
	int failure = 0;
	int size = sizeof(failure);
	if (getsockopt(socket->handle, SOL_SOCKET, SO_ERROR, (char*)&failure, &size) != 0) {
		failure = WSAGetLastError();
	}
	if (failure == 0) {
		struct sockaddr_storage peer;
		int peerLength = sizeof(peer);
		if (getpeername(socket->handle, (struct sockaddr*)&peer, &peerLength) == 0) {
			socket->connecting = false;
			return nil;
		}
		failure = WSAGetLastError();
		if (failure == WSAENOTCONN) {
			return net.ErrWouldBlock;
		}
	}
	socket->connecting = false;
	return socketError(failure);
}

error cframework_net_Connect(SocketRef socket, Address address) {
	Ensure(socket != nil);
	if (socket->connecting) {
		return connectionOutcome(socket);  // event-loop code, asking again
	}
	NativeAddress native;
	int length = nativeAddress(socket->family, address, &native);
	if (connect(socket->handle, &native.any, length) == 0) {
		return socket->kind == net.Udp ? reportUnreachable(socket->handle, true) : nil;
	}
	int code = WSAGetLastError();
	if (code != WSAEWOULDBLOCK) {
		return socketError(code);
	}
	socket->connecting = true;
	for (;;) {
		error err = waitFor(socket->handle, true, socket->sendTimeout);
		if (err == errors.Timeout) {
			socket->connecting = false;
		}
		err = err != nil ? err : connectionOutcome(socket);	// select said done, one way or the other
		if (err != net.ErrWouldBlock || cframeworkCurrentTask() == nil) {
			return err;	 // a task goes on waiting until the connection is made or has failed
		}
	}
}

error cframeworkSocketListen(SocketRef socket, usize backlog) {
	Ensure(socket != nil);
	Ensure(socket->kind == net.Tcp);
	int queue = backlog == 0 || backlog > (usize)SOMAXCONN ? SOMAXCONN : (int)backlog;
	return optionResult(listen(socket->handle, queue));
}

error cframework_net_Accept(SocketRef listener, AllocatorRef allocator, SocketRefRef accepted, AddressRef from) {
	Ensure(listener != nil);
	Ensure(listener->kind == net.Tcp);
	Ensure(allocator != nil);
	Ensure(accepted != nil);
	*accepted = nil;
	SocketRef made = nil;
	error err = newRecord(allocator, &made, net.Tcp, listener->family);
	if (err != nil) {
		return err;
	}
	for (;;) {
		NativeAddress peer;
		int length = sizeof(peer);
		SOCKET handle = accept(listener->handle, &peer.any, &length);
		if (handle != INVALID_SOCKET) {
			if (from != nil) {
				*from = addressOf(&peer.any);
			}
			return finish(made, handle, true, accepted);
		}
		int code = WSAGetLastError();
		if (code == WSAECONNRESET) {
			continue;  // one that was reset while it waited; the next may be fine
		}
		err = code == WSAEWOULDBLOCK ? waitFor(listener->handle, false, listener->receiveTimeout) : socketError(code);
		if (err != nil) {
			cframeworkFree(allocator, made, 1, sizeof(Socket), alignof(Socket), cframeworkAllocationHere);
			return err;
		}
	}
}

error cframework_net_Send(SocketRef socket, byteArrayMC data, usizeRef sent) {
	Ensure(socket != nil);
	usize done = 0;
	error err = nil;
	do {
		usize left = data.Length - done;
		int wrote = send(socket->handle, (char const*)data.Data + done, left < largestCall ? (int)left : largestCall, 0);
		if (wrote >= 0) {
			done += (usize)wrote;
			if (socket->kind == net.Udp) {
				break;	// one datagram, whole
			}
		} else {
			int code = WSAGetLastError();
			err = code == WSAEWOULDBLOCK ? waitFor(socket->handle, true, socket->sendTimeout) : socketError(code);
		}
	} while (err == nil && done < data.Length);
	if (sent != nil) {
		*sent = done;
	}
	return err;
}

// one datagram; Windows fails the call with WSAEMSGSIZE when it was longer than the buffer, and drops the rest
static error receiveDatagram(SocketRef socket, byteArray into, usizeRef count, AddressRef from) {
	char empty;
	for (;;) {
		NativeAddress sender;
		int length = sizeof(sender);
		int got = recvfrom(socket->handle, into.Length > 0 ? (char*)into.Data : &empty, into.Length < largestCall ? (int)into.Length : largestCall,
						   0, &sender.any, &length);
		if (got >= 0) {
			*count = (usize)got;
			if (from != nil) {
				*from = addressOf(&sender.any);
			}
			return nil;
		}
		int code = WSAGetLastError();
		if (code == WSAECONNRESET) {
			return net.ErrConnectionRefused;  // connected UDP: the port at the other end is closed
		}
		error err = code == WSAEWOULDBLOCK ? waitFor(socket->handle, false, socket->receiveTimeout) : socketError(code);
		if (err != nil) {
			return err;
		}
	}
}

error cframework_net_Receive(SocketRef socket, byteArray into, usizeRef count) {
	Ensure(socket != nil);
	Ensure(count != nil);
	*count = 0;
	if (socket->kind == net.Udp) {
		return receiveDatagram(socket, into, count, nil);
	}
	Ensure(into.Length > 0);  // 0 bytes received means the other side closed
	for (;;) {
		int got = recv(socket->handle, (char*)into.Data, into.Length < largestCall ? (int)into.Length : largestCall, 0);
		if (got >= 0) {
			*count = (usize)got;
			return nil;
		}
		int code = WSAGetLastError();
		error err = code == WSAEWOULDBLOCK ? waitFor(socket->handle, false, socket->receiveTimeout) : socketError(code);
		if (err != nil) {
			return err;
		}
	}
}

error cframework_net_SendTo(SocketRef socket, byteArrayMC data, Address to) {
	Ensure(socket != nil);
	Ensure(socket->kind == net.Udp);
	NativeAddress native;
	int length = nativeAddress(socket->family, to, &native);
	if (data.Length > largestCall) {
		return net.ErrMessageTooLong;
	}
	char const empty = 0;
	for (;;) {
		if (sendto(socket->handle, data.Length > 0 ? (char const*)data.Data : &empty, (int)data.Length, 0, &native.any, length) >= 0) {
			return nil;
		}
		int code = WSAGetLastError();
		error err = code == WSAEWOULDBLOCK ? waitFor(socket->handle, true, socket->sendTimeout) : socketError(code);
		if (err != nil) {
			return err;
		}
	}
}

error cframework_net_ReceiveFrom(SocketRef socket, byteArray into, usizeRef count, AddressRef from) {
	Ensure(socket != nil);
	Ensure(socket->kind == net.Udp);
	Ensure(count != nil);
	Ensure(from != nil);
	*count = 0;
	*from = (Address){};
	return receiveDatagram(socket, into, count, from);
}

error cframework_net_LocalAddress(SocketRef socket, AddressRef address) {
	Ensure(socket != nil);
	Ensure(address != nil);
	NativeAddress native;
	int length = sizeof(native);
	if (getsockname(socket->handle, &native.any, &length) != 0) {
		*address = (Address){};
		return lastError();
	}
	*address = addressOf(&native.any);
	return nil;
}

// ~~~~ watches

SocketWatchRef cframework_net_NewWatch(EventLoopRef loop, SocketRef socket, Readiness wanted, ReadyCode code, pointer context) {
	Ensure(socket != nil);
	if (socket->watch != nil) {
		Panic("a socket has one watch");
	}
	return cframeworkNewReadyWatch(loop, (uintptr)socket->handle, wanted, code, context, &socket->watch);
}

void cframework_net_ChangeWatch(SocketWatchRef watch, Readiness wanted) { cframeworkReadyWatchChange(watch, wanted); }

void cframework_net_DeleteWatch(SocketWatchRefRef watch) { cframeworkDeleteReadyWatch(watch); }

// ~~~~ options

error cframework_net_SetBroadcast(SocketRef socket, bool allowed) {
	Ensure(socket != nil);
	return optionResult(setDword(socket->handle, SOL_SOCKET, SO_BROADCAST, allowed));
}

error cframework_net_SetBufferSizes(SocketRef socket, usize receive, usize send) {
	Ensure(socket != nil);
	if (receive > 0 && setDword(socket->handle, SOL_SOCKET, SO_RCVBUF, receive > INT_MAX ? INT_MAX : (DWORD)receive) != 0) {
		return lastError();
	}
	if (send > 0 && setDword(socket->handle, SOL_SOCKET, SO_SNDBUF, send > INT_MAX ? INT_MAX : (DWORD)send) != 0) {
		return lastError();
	}
	return nil;
}

error cframework_net_SetNoDelay(SocketRef socket, bool noDelay) {
	Ensure(socket != nil);
	Ensure(socket->kind == net.Tcp);
	return optionResult(setDword(socket->handle, IPPROTO_TCP, TCP_NODELAY, noDelay));
}

// whole seconds, as the OS counts them here: rounded up, at least 1
static DWORD seconds(Duration duration) {
	Duration whole = (duration + chrono.Second - 1) / chrono.Second;
	return whole < 1 ? 1 : whole > INT_MAX ? INT_MAX : (DWORD)whole;
}

// TCP_KEEPIDLE, TCP_KEEPINTVL and TCP_KEEPCNT: Windows 10 1709 and later
error cframework_net_SetKeepAlive(SocketRef socket, Duration idle, Duration interval, uint32 count) {
	Ensure(socket != nil);
	Ensure(socket->kind == net.Tcp);
	Ensure(idle >= 0);
	if (idle == 0) {
		return optionResult(setDword(socket->handle, SOL_SOCKET, SO_KEEPALIVE, 0));
	}
	Ensure(interval > 0 && count > 0);
	SOCKET handle = socket->handle;
	if (setDword(handle, SOL_SOCKET, SO_KEEPALIVE, 1) != 0 || setDword(handle, IPPROTO_TCP, TCP_KEEPIDLE, seconds(idle)) != 0 ||
		setDword(handle, IPPROTO_TCP, TCP_KEEPINTVL, seconds(interval)) != 0 ||
		setDword(handle, IPPROTO_TCP, TCP_KEEPCNT, count > INT_MAX ? INT_MAX : count) != 0) {
		return lastError();
	}
	return nil;
}

// IPv6 sockets set their IPv4 side too, for the IPv4 peers a dual-stack socket has
error cframework_net_SetHopLimit(SocketRef socket, uint8 hops) {
	Ensure(socket != nil);
	Ensure(hops > 0);
	if (socket->family == net.IPv4) {
		return optionResult(setDword(socket->handle, IPPROTO_IP, IP_TTL, hops));
	}
	(void)setDword(socket->handle, IPPROTO_IP, IP_TTL, hops);
	return optionResult(setDword(socket->handle, IPPROTO_IPV6, IPV6_UNICAST_HOPS, hops));
}

error cframework_net_SetDoNotFragment(SocketRef socket, bool doNotFragment) {
	Ensure(socket != nil);
	if (socket->family == net.IPv4) {
		return optionResult(setDword(socket->handle, IPPROTO_IP, IP_DONTFRAGMENT, doNotFragment));
	}
	(void)setDword(socket->handle, IPPROTO_IP, IP_DONTFRAGMENT, doNotFragment);
	return optionResult(setDword(socket->handle, IPPROTO_IPV6, IPV6_DONTFRAG, doNotFragment));
}

// RFC 3678's calls, which name the interface by its index on IPv4 and IPv6 alike
static error membership(SocketRef socket, Address group, uint32 interfaceIndex, bool join) {
	Ensure(socket != nil);
	Ensure(socket->kind == net.Udp);
	Ensure(group.Family == net.IPv4 || group.Family == net.IPv6);
	struct group_req request;
	memset(&request, 0, sizeof(request));
	request.gr_interface = interfaceIndex;
	NativeAddress native;
	int length = nativeAddress(group.Family, group, &native);  // the group as its own family, not mapped
	memcpy(&request.gr_group, &native, (usize)length);
	int level = group.Family == net.IPv4 ? IPPROTO_IP : IPPROTO_IPV6;
	return optionResult(setsockopt(socket->handle, level, join ? MCAST_JOIN_GROUP : MCAST_LEAVE_GROUP, (char const*)&request, sizeof(request)));
}

error cframework_net_JoinGroup(SocketRef socket, Address group, uint32 interfaceIndex) { return membership(socket, group, interfaceIndex, true); }
error cframework_net_LeaveGroup(SocketRef socket, Address group, uint32 interfaceIndex) { return membership(socket, group, interfaceIndex, false); }

// IPv4's IP_MULTICAST_IF takes an interface index too, written as an address 0.x.x.x in network order
error cframework_net_SetMulticast(SocketRef socket, uint32 interfaceIndex, uint8 hops, bool loopback) {
	Ensure(socket != nil);
	Ensure(socket->kind == net.Udp);
	SOCKET handle = socket->handle;
	if (socket->family == net.IPv6) {
		if (setDword(handle, IPPROTO_IPV6, IPV6_MULTICAST_IF, interfaceIndex) != 0 || setDword(handle, IPPROTO_IPV6, IPV6_MULTICAST_HOPS, hops) != 0 ||
			setDword(handle, IPPROTO_IPV6, IPV6_MULTICAST_LOOP, loopback) != 0) {
			return lastError();
		}
		return nil;
	}
	Ensure(interfaceIndex < 1u << 24);
	if (setDword(handle, IPPROTO_IP, IP_MULTICAST_IF, htonl(interfaceIndex)) != 0 || setDword(handle, IPPROTO_IP, IP_MULTICAST_TTL, hops) != 0 ||
		setDword(handle, IPPROTO_IP, IP_MULTICAST_LOOP, loopback) != 0) {
		return lastError();
	}
	return nil;
}

// ~~~~ network interfaces: an interface's name is its alias, the name the user sees ("Ethernet")

bool cframeworkSocketInterfaceIndex(string name, uint32Ref index);
usize cframeworkSocketInterfaceName(uint32 index, charArray into);
void cframeworkSortInterfaces(NetworkInterfaceListRef interfaces);

bool cframeworkSocketInterfaceIndex(string name, uint32Ref index) {
	wchar_t alias[IF_MAX_STRING_SIZE + 1];
	if (name.Length > IF_MAX_STRING_SIZE || memchr(name.Data, 0, name.Length) != nil) {
		return false;
	}
	int length = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, name.Data, (int)name.Length, alias, IF_MAX_STRING_SIZE);
	if (length <= 0) {
		return false;
	}
	alias[length] = 0;
	NET_LUID luid;
	NET_IFINDEX found;
	if (ConvertInterfaceAliasToLuid(alias, &luid) != NO_ERROR || ConvertInterfaceLuidToIndex(&luid, &found) != NO_ERROR) {
		return false;
	}
	*index = found;
	return true;
}

usize cframeworkSocketInterfaceName(uint32 index, charArray into) {
	NET_LUID luid;
	wchar_t alias[IF_MAX_STRING_SIZE + 1];
	if (ConvertInterfaceIndexToLuid(index, &luid) != NO_ERROR || ConvertInterfaceLuidToAlias(&luid, alias, IF_MAX_STRING_SIZE + 1) != NO_ERROR) {
		return 0;
	}
	int length = WideCharToMultiByte(CP_UTF8, 0, alias, -1, into.Data, (int)(into.Length < INT_MAX ? into.Length : INT_MAX), nil, nil);
	return length > 1 ? (usize)length - 1 : 0;	// without the terminator; 0 when it did not fit
}

// the adapters, in a buffer from the allocator that grows while the OS says it is too small
static error readAdapters(AllocatorRef allocator, IP_ADAPTER_ADDRESSES** adapters, ULONG* size) {
	ULONG flags = GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER;
	*size = adapterBuffer;
	for (int32 attempt = 0; attempt < adapterAttempts; attempt++) {
		*adapters = cframeworkAllocate(allocator, *size, 1, 8, cframeworkAllocationHere);
		if (*adapters == nil) {
			return errors.OutOfMemory;
		}
		ULONG asked = *size;
		ULONG result = GetAdaptersAddresses(AF_UNSPEC, flags, nil, *adapters, size);
		if (result == NO_ERROR) {
			*size = asked;
			return nil;
		}
		cframeworkFree(allocator, *adapters, asked, 1, 8, cframeworkAllocationHere);
		*adapters = nil;
		if (result == ERROR_NO_DATA) {
			*size = 0;
			return nil;
		}
		if (result != ERROR_BUFFER_OVERFLOW) {
			return result == ERROR_NOT_ENOUGH_MEMORY ? errors.OutOfMemory : errors.System;
		}
	}
	return errors.System;  // the adapters kept changing
}

// 32-bit Windows places the records 4 bytes apart where their types ask for 8 (they hold a 64-bit field): each is
// read through a copy, and the links between them are kept as untyped pointers, since a misaligned record read in
// place, or even handed to memcpy as its own type, is undefined, and the sanitizer of a Debug build stops there
static IP_ADAPTER_ADDRESSES adapterAt(void const* at) {
	IP_ADAPTER_ADDRESSES adapter;
	memcpy(&adapter, at, sizeof(adapter));
	return adapter;
}

static IP_ADAPTER_UNICAST_ADDRESS unicastAt(void const* at) {
	IP_ADAPTER_UNICAST_ADDRESS unicast;
	memcpy(&unicast, at, sizeof(unicast));
	return unicast;
}

static usize nameBytes(IP_ADAPTER_ADDRESSES const* adapter) {
	int length = WideCharToMultiByte(CP_UTF8, 0, adapter->FriendlyName, -1, nil, 0, nil, nil);
	return length > 1 ? (usize)length - 1 : 0;
}

error cframework_net_ReadInterfaces(AllocatorRef allocator, NetworkInterfaceListingRef listing) {
	Ensure(allocator != nil);
	Ensure(listing != nil);
	*listing = (NetworkInterfaceListing){};
	IP_ADAPTER_ADDRESSES* adapters;
	ULONG size;
	error err = readAdapters(allocator, &adapters, &size);
	if (err != nil) {
		return err;
	}
	// counted first, so the lists never grow and the views into them stay put
	usize interfaces = 0;
	usize addresses = 0;
	usize names = 0;
	for (void const* at = adapters; at != nil;) {
		IP_ADAPTER_ADDRESSES adapter = adapterAt(at);
		interfaces++;
		names += nameBytes(&adapter);
		for (void const* unicast = adapter.FirstUnicastAddress; unicast != nil; unicast = unicastAt(unicast).Next) {
			addresses++;
		}
		at = adapter.Next;
	}
	NetworkInterfaceListing made = {
		NetworkInterfaceListNew(allocator, (ListOptions){.Capacity = interfaces + 1}),
		InterfaceAddressListNew(allocator, (ListOptions){.Capacity = addresses + 1}),
		charListNew(allocator, (ListOptions){.Capacity = names + 1}),
	};
	if (made.Interfaces.Capacity <= interfaces || made.addresses.Capacity <= addresses || made.names.Capacity <= names) {
		err = errors.OutOfMemory;
	}
	for (void const* at = adapters; err == nil && at != nil;) {
		IP_ADAPTER_ADDRESSES adapter = adapterAt(at);
		NetworkInterface found = {};
		usize nameLength = nameBytes(&adapter);
		char* name = made.names.Data + made.names.Length;
		if (nameLength > 0) {
			WideCharToMultiByte(CP_UTF8, 0, adapter.FriendlyName, -1, name, (int)nameLength + 1, nil, nil);
		}
		made.names.Length += nameLength;
		found.Name = (string){name, nameLength};
		found.Index = adapter.IfIndex != 0 ? adapter.IfIndex : adapter.Ipv6IfIndex;
		found.Up = adapter.OperStatus == IfOperStatusUp;
		found.Loopback = adapter.IfType == IF_TYPE_SOFTWARE_LOOPBACK;
		found.Mtu = adapter.Mtu;
		if (!found.Loopback && adapter.PhysicalAddressLength <= sizeof(found.HardwareAddress)) {
			memcpy(found.HardwareAddress, adapter.PhysicalAddress, adapter.PhysicalAddressLength);
			found.HardwareAddressLength = (uint8)adapter.PhysicalAddressLength;
		}
		usize first = made.addresses.Length;
		for (void const* next = adapter.FirstUnicastAddress; err == nil && next != nil;) {
			IP_ADAPTER_UNICAST_ADDRESS unicast = unicastAt(next);
			NativeAddress native = {};
			memcpy(&native, unicast.Address.lpSockaddr, (usize)unicast.Address.iSockaddrLength < sizeof(native) ? (usize)unicast.Address.iSockaddrLength : sizeof(native));
			InterfaceAddress address = {addressOf(&native.any), unicast.OnLinkPrefixLength};
			address.Address.Port = 0;
			err = append(&made.addresses, address);
			next = unicast.Next;
		}
		found.Addresses = (InterfaceAddressArrayMC){made.addresses.Data + first, made.addresses.Length - first};
		err = err != nil ? err : append(&made.Interfaces, found);
		at = adapter.Next;
	}
	if (adapters != nil) {
		cframeworkFree(allocator, adapters, size, 1, 8, cframeworkAllocationHere);
	}
	if (err != nil) {
		net.DeleteInterfaceListing(&made);
		return err;
	}
	cframeworkSortInterfaces(&made.Interfaces);
	*listing = made;
	return nil;
}

#endif
