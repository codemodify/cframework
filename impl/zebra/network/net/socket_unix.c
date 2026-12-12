// accept4, SOCK_CLOEXEC and the IPv6 options (glibc hides them in strict C99); asked for before any system header
#define _GNU_SOURCE
#if defined(__APPLE__)
#define _DARWIN_C_SOURCE		// SO_NOSIGPIPE, sockaddr_dl
#define __APPLE_USE_RFC_3542	// IPV6_DONTFRAG and the other RFC 3542 options
#endif

#include <cframework/chrono>
#include <cframework/memory>
#include <cframework/network/net>

#if defined(cframework_os_unix)

#include <errno.h>
#include <fcntl.h>
#include <ifaddrs.h>
#include <limits.h>
#include <net/if.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <unistd.h>
#if defined(cframework_os_linux)
#include <netpacket/packet.h>  // sockaddr_ll: an interface's hardware address
#else
#include <net/if_dl.h>	// sockaddr_dl
#endif

// Every socket is made non-blocking and close-on-exec in the same call where the OS has one (Linux, FreeBSD);
// macOS sets both just after, which is safe there because the exec block starts programs with
// POSIX_SPAWN_CLOEXEC_DEFAULT. A call that would block waits in poll() on that one socket, then tries again.
// Interrupted calls are repeated. SIGPIPE is kept away per call (MSG_NOSIGNAL) or per socket (SO_NOSIGPIPE). On a
// thread running an event loop nothing waits: a call that would is net.ErrWouldBlock.

enum {
	largestCall = 1 << 30,	// bytes per send or receive; the OS may take less than it is asked anyway
};

#if defined(MSG_NOSIGNAL)
#define sendFlags MSG_NOSIGNAL
#else
#define sendFlags 0	 // SO_NOSIGPIPE on the socket instead
#endif

struct Socket {
	int descriptor;
	SocketKind kind;
	AddressFamily family;
	Duration receiveTimeout;
	Duration sendTimeout;
	AllocatorRef allocator;
	pointer cleanup;
	ReadyWatchRef watch;  // set and cleared by the event loop
	bool connecting;	  // a connection started in event-loop code, not yet known to be done
};

static error socketError(int code) {
	switch (code) {
	case EADDRINUSE:
		return net.ErrAddressInUse;
	case EADDRNOTAVAIL:
		return net.ErrAddressNotAvailable;
	case ECONNREFUSED:
		return net.ErrConnectionRefused;
	case ECONNRESET:
	case ECONNABORTED:
	case EPIPE:
	case ENOTCONN:
		return net.ErrConnectionReset;
	case EHOSTUNREACH:
#if defined(EHOSTDOWN)
	case EHOSTDOWN:
#endif
		return net.ErrHostUnreachable;
	case ENETUNREACH:
	case ENETDOWN:
		return net.ErrNetworkUnreachable;
	case EMSGSIZE:
		return net.ErrMessageTooLong;
	case ETIMEDOUT:
		return errors.Timeout;
	case EACCES:
	case EPERM:
		return errors.PermissionDenied;
	case EAFNOSUPPORT:
	case EPROTONOSUPPORT:
		return errors.NotSupported;
	case ENOMEM:
		return errors.OutOfMemory;
	default:
		return errors.System;
	}
}

static bool wouldBlock(int code) { return code == EAGAIN || code == EWOULDBLOCK; }

// not repeated when interrupted: Linux has closed the descriptor by then, and it may already be someone else's
static void closeDescriptor(int descriptor) { close(descriptor); }

// a loop's callback, which must not wait; a task on the loop waits as a plain thread does, suspending only itself
static bool eventLoopCode(void) { return cframeworkInsideEventLoop() && cframeworkCurrentTask() == nil; }

// waits until the socket can be read (POLLIN) or written (POLLOUT), or `timeout` passes; 0 waits for ever. An error
// on the socket also ends the wait: the call that follows reports it.
static error waitFor(int descriptor, short events, Duration timeout) {
	if (cframeworkCurrentTask() != nil) {
		uint8 wanted = (events & POLLIN) ? eventloop.ReadyToRead : eventloop.ReadyToWrite;
		return cframeworkTaskHooksInstalled()->waitReady((uintptr)descriptor, wanted, timeout, timeout == 0);
	}
	if (cframeworkInsideEventLoop()) {
		return net.ErrWouldBlock;  // the socket's watch says when to try again
	}
	Instant deadline = chrono.Add(chrono.Now(), timeout);
	for (;;) {
		int milliseconds = -1;
		if (timeout > 0) {
			Duration left = chrono.Until(deadline);
			if (left <= 0) {
				return errors.Timeout;
			}
			Duration rounded = (left + chrono.Millisecond - 1) / chrono.Millisecond;	// never 0 while time is left
			milliseconds = rounded > INT_MAX ? INT_MAX : (int)rounded;
		}
		struct pollfd watched = {descriptor, events, 0};
		int ready = poll(&watched, 1, milliseconds);
		if (ready > 0) {
			return nil;
		}
		if (ready < 0 && errno != EINTR) {
			return socketError(errno);
		}
	}
}

static int setInt(int descriptor, int level, int name, int value) {
	return setsockopt(descriptor, level, name, &value, sizeof(value));
}

static error optionResult(int result) { return result == 0 ? nil : socketError(errno); }

// ~~~~ addresses as the OS has them

typedef union {
	struct sockaddr any;
	struct sockaddr_in v4;
	struct sockaddr_in6 v6;
	struct sockaddr_storage storage;
} NativeAddress;

// on an IPv6 socket an IPv4 address goes as ::ffff:a.b.c.d, which the dual-stack socket sends as IPv4
static socklen_t nativeAddress(SocketRefMC socket, Address address, NativeAddress* native) {
	Ensure(address.Family == net.IPv4 || address.Family == net.IPv6);
	Ensure(socket->family == net.IPv6 || address.Family == net.IPv4);	 // an IPv4 socket cannot reach IPv6
	memset(native, 0, sizeof(*native));
	if (socket->family == net.IPv4) {
		native->v4.sin_family = AF_INET;
		native->v4.sin_port = htons(address.Port);
		memcpy(&native->v4.sin_addr, address.Bytes, 4);
#if !defined(cframework_os_linux)
		native->v4.sin_len = sizeof(native->v4);
#endif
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
#if !defined(cframework_os_linux)
	native->v6.sin6_len = sizeof(native->v6);
#endif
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
	closeDescriptor(socket->descriptor);
}

// what every new socket gets, made or accepted
static error prepare(int descriptor, SocketKind kind, AddressFamily family, bool accepted) {
#if !(defined(SOCK_CLOEXEC) && defined(SOCK_NONBLOCK))
	if (fcntl(descriptor, F_SETFD, FD_CLOEXEC) != 0 || fcntl(descriptor, F_SETFL, fcntl(descriptor, F_GETFL) | O_NONBLOCK) != 0) {
		return socketError(errno);
	}
#endif
#if !defined(MSG_NOSIGNAL) && defined(SO_NOSIGPIPE)
	if (kind == net.Tcp && setInt(descriptor, SOL_SOCKET, SO_NOSIGPIPE, 1) != 0) {
		return socketError(errno);
	}
#endif
	if (accepted) {
		return nil;
	}
	// dual-stack where the OS allows it; where it does not (OpenBSD), the socket stays IPv6 only
	if (family == net.IPv6) {
		(void)setInt(descriptor, IPPROTO_IPV6, IPV6_V6ONLY, 0);
	}
	// a listener restarted at once must not wait for its last connections to finish closing (TIME_WAIT); unix's
	// SO_REUSEADDR allows only that, never two listeners on one port
	if (kind == net.Tcp && setInt(descriptor, SOL_SOCKET, SO_REUSEADDR, 1) != 0) {
		return socketError(errno);
	}
	return nil;
}

// the record first, so running out of memory never leaves a descriptor open
static error newRecord(AllocatorRef allocator, SocketRefRef record, SocketKind kind, AddressFamily family) {
	SocketRef made = cframeworkAllocate(allocator, 1, sizeof(Socket), alignof(Socket), cframeworkAllocationHere);
	if (made == nil) {
		return errors.OutOfMemory;
	}
	made->descriptor = -1;
	made->kind = kind;
	made->family = family;
	made->allocator = allocator;
	*record = made;
	return nil;
}

// takes the descriptor in, or closes it and frees the record
static error finish(SocketRef made, int descriptor, bool accepted, SocketRefRef result) {
	made->descriptor = descriptor;
	error err = prepare(descriptor, made->kind, made->family, accepted);
	if (err == nil && memory.AddCleanup(made->allocator, socketCleanup, made, &made->cleanup) != nil) {
		err = errors.OutOfMemory;
	}
	if (err != nil) {
		closeDescriptor(descriptor);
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
	SocketRef made = nil;
	error err = newRecord(allocator, &made, kind, family);
	if (err != nil) {
		return err;
	}
	int type = kind == net.Tcp ? SOCK_STREAM : SOCK_DGRAM;
#if defined(SOCK_CLOEXEC) && defined(SOCK_NONBLOCK)
	type |= SOCK_CLOEXEC | SOCK_NONBLOCK;
#endif
	int descriptor = socket(family == net.IPv6 ? AF_INET6 : AF_INET, type, 0);
	if (descriptor < 0) {
		err = socketError(errno);
		cframeworkFree(allocator, made, 1, sizeof(Socket), alignof(Socket), cframeworkAllocationHere);
		return err;
	}
	return finish(made, descriptor, false, created);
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
	closeDescriptor(deleting->descriptor);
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
	socklen_t length = nativeAddress(socket, address, &native);
	return optionResult(bind(socket->descriptor, &native.any, length));
}

// how a connection under way stands: nil when it is made, its error, or net.ErrWouldBlock while it goes on
static error connectionOutcome(SocketRef socket) {
	int failure = 0;
	socklen_t size = sizeof(failure);
	if (getsockopt(socket->descriptor, SOL_SOCKET, SO_ERROR, &failure, &size) != 0) {
		failure = errno;
	}
	if (failure == 0) {
		struct sockaddr_storage peer;
		socklen_t peerLength = sizeof(peer);
		if (getpeername(socket->descriptor, (struct sockaddr*)&peer, &peerLength) == 0) {
			socket->connecting = false;
			return nil;
		}
		if (errno == ENOTCONN) {
			return net.ErrWouldBlock;
		}
		failure = errno;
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
	socklen_t length = nativeAddress(socket, address, &native);
	if (connect(socket->descriptor, &native.any, length) == 0) {
		return nil;
	}
	if (errno != EINPROGRESS && errno != EINTR && errno != EALREADY) {
		return errno == EISCONN ? nil : socketError(errno);
	}
	// the connection goes on without us; writable means it is done, one way or the other
	socket->connecting = true;
	for (;;) {
		error err = waitFor(socket->descriptor, POLLOUT, socket->sendTimeout);
		if (err == nil) {
			err = connectionOutcome(socket);
		}
		if (err != net.ErrWouldBlock || eventLoopCode()) {
			if (err == errors.Timeout) {
				socket->connecting = false;
			}
			return err;
		}
	}
}

error cframeworkSocketListen(SocketRef socket, usize backlog) {
	Ensure(socket != nil);
	Ensure(socket->kind == net.Tcp);
	int queue = backlog == 0 || backlog > (usize)SOMAXCONN ? SOMAXCONN : (int)backlog;
	return optionResult(listen(socket->descriptor, queue));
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
		socklen_t length = sizeof(peer);
#if defined(SOCK_CLOEXEC) && defined(SOCK_NONBLOCK)
		int descriptor = accept4(listener->descriptor, &peer.any, &length, SOCK_CLOEXEC | SOCK_NONBLOCK);
#else
		int descriptor = accept(listener->descriptor, &peer.any, &length);
#endif
		if (descriptor >= 0) {
			if (from != nil) {
				*from = addressOf(&peer.any);
			}
			return finish(made, descriptor, true, accepted);
		}
		if (errno == EINTR || errno == ECONNABORTED) {
			continue;  // ECONNABORTED: one that was reset while it waited; the next may be fine
		}
		err = wouldBlock(errno) ? waitFor(listener->descriptor, POLLIN, listener->receiveTimeout) : socketError(errno);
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
		ssize_t wrote = send(socket->descriptor, data.Data + done, left < largestCall ? left : largestCall, sendFlags);
		if (wrote >= 0) {
			done += (usize)wrote;
			if (socket->kind == net.Udp) {
				break;	// one datagram, whole
			}
		} else if (wouldBlock(errno)) {
			err = waitFor(socket->descriptor, POLLOUT, socket->sendTimeout);
		} else if (errno != EINTR) {
			err = socketError(errno);
		}
	} while (err == nil && done < data.Length);
	if (sent != nil) {
		*sent = done;
	}
	return err;
}

// one datagram; recvmsg tells when it was longer than the buffer, on every unix, where recvfrom would cut it
// silently
static error receiveDatagram(SocketRef socket, byteArray into, usizeRef count, AddressRef from) {
	for (;;) {
		NativeAddress sender;
		struct iovec part = {into.Data, into.Length};
		struct msghdr message;
		memset(&message, 0, sizeof(message));
		message.msg_name = &sender;
		message.msg_namelen = sizeof(sender);
		message.msg_iov = &part;
		message.msg_iovlen = 1;
		ssize_t got = recvmsg(socket->descriptor, &message, 0);
		if (got >= 0) {
			if ((message.msg_flags & MSG_TRUNC) != 0) {
				return net.ErrMessageTooLong;
			}
			*count = (usize)got;
			if (from != nil) {
				*from = addressOf(&sender.any);
			}
			return nil;
		}
		if (errno == EINTR) {
			continue;
		}
		error err = wouldBlock(errno) ? waitFor(socket->descriptor, POLLIN, socket->receiveTimeout) : socketError(errno);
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
		ssize_t got = recv(socket->descriptor, into.Data, into.Length < largestCall ? into.Length : largestCall, 0);
		if (got >= 0) {
			*count = (usize)got;
			return nil;
		}
		if (errno == EINTR) {
			continue;
		}
		error err = wouldBlock(errno) ? waitFor(socket->descriptor, POLLIN, socket->receiveTimeout) : socketError(errno);
		if (err != nil) {
			return err;
		}
	}
}

error cframework_net_SendTo(SocketRef socket, byteArrayMC data, Address to) {
	Ensure(socket != nil);
	Ensure(socket->kind == net.Udp);
	NativeAddress native;
	socklen_t length = nativeAddress(socket, to, &native);
	for (;;) {
		if (sendto(socket->descriptor, data.Data, data.Length, sendFlags, &native.any, length) >= 0) {
			return nil;
		}
		if (errno == EINTR) {
			continue;
		}
		error err = wouldBlock(errno) ? waitFor(socket->descriptor, POLLOUT, socket->sendTimeout) : socketError(errno);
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
	socklen_t length = sizeof(native);
	if (getsockname(socket->descriptor, &native.any, &length) != 0) {
		*address = (Address){};
		return socketError(errno);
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
	return cframeworkNewReadyWatch(loop, (uintptr)socket->descriptor, wanted, code, context, &socket->watch);
}

void cframework_net_ChangeWatch(SocketWatchRef watch, Readiness wanted) { cframeworkReadyWatchChange(watch, wanted); }

void cframework_net_DeleteWatch(SocketWatchRefRef watch) { cframeworkDeleteReadyWatch(watch); }

// ~~~~ options

error cframework_net_SetBroadcast(SocketRef socket, bool allowed) {
	Ensure(socket != nil);
	return optionResult(setInt(socket->descriptor, SOL_SOCKET, SO_BROADCAST, allowed));
}

error cframework_net_SetBufferSizes(SocketRef socket, usize receive, usize send) {
	Ensure(socket != nil);
	if (receive > 0 && setInt(socket->descriptor, SOL_SOCKET, SO_RCVBUF, receive > INT_MAX ? INT_MAX : (int)receive) != 0) {
		return socketError(errno);
	}
	if (send > 0 && setInt(socket->descriptor, SOL_SOCKET, SO_SNDBUF, send > INT_MAX ? INT_MAX : (int)send) != 0) {
		return socketError(errno);
	}
	return nil;
}

error cframework_net_SetNoDelay(SocketRef socket, bool noDelay) {
	Ensure(socket != nil);
	Ensure(socket->kind == net.Tcp);
	return optionResult(setInt(socket->descriptor, IPPROTO_TCP, TCP_NODELAY, noDelay));
}

// whole seconds, as the OS counts them here: rounded up, at least 1
static int seconds(Duration duration) {
	Duration whole = (duration + chrono.Second - 1) / chrono.Second;
	return whole < 1 ? 1 : whole > INT_MAX ? INT_MAX : (int)whole;
}

error cframework_net_SetKeepAlive(SocketRef socket, Duration idle, Duration interval, uint32 count) {
	Ensure(socket != nil);
	Ensure(socket->kind == net.Tcp);
	Ensure(idle >= 0);
	if (idle == 0) {
		return optionResult(setInt(socket->descriptor, SOL_SOCKET, SO_KEEPALIVE, 0));
	}
	Ensure(interval > 0 && count > 0);
	int descriptor = socket->descriptor;
#if defined(TCP_KEEPIDLE)
	int idleOption = TCP_KEEPIDLE;
#else
	int idleOption = TCP_KEEPALIVE;	 // macOS's name for it
#endif
	if (setInt(descriptor, IPPROTO_TCP, idleOption, seconds(idle)) != 0 ||
		setInt(descriptor, IPPROTO_TCP, TCP_KEEPINTVL, seconds(interval)) != 0 ||
		setInt(descriptor, IPPROTO_TCP, TCP_KEEPCNT, count > INT_MAX ? INT_MAX : (int)count) != 0) {
		return socketError(errno);
	}
	return optionResult(setInt(descriptor, SOL_SOCKET, SO_KEEPALIVE, 1));
}

// IPv6 sockets set their IPv4 side too, for the IPv4 peers a dual-stack socket has; the systems that do not take
// IPv4 options on an IPv6 socket keep their default there
error cframework_net_SetHopLimit(SocketRef socket, uint8 hops) {
	Ensure(socket != nil);
	Ensure(hops > 0);
	if (socket->family == net.IPv4) {
		return optionResult(setInt(socket->descriptor, IPPROTO_IP, IP_TTL, hops));
	}
	(void)setInt(socket->descriptor, IPPROTO_IP, IP_TTL, hops);
	return optionResult(setInt(socket->descriptor, IPPROTO_IPV6, IPV6_UNICAST_HOPS, hops));
}

static int doNotFragmentIPv4(int descriptor, bool doNotFragment) {
#if defined(IP_MTU_DISCOVER)
	return setInt(descriptor, IPPROTO_IP, IP_MTU_DISCOVER, doNotFragment ? IP_PMTUDISC_DO : IP_PMTUDISC_DONT);
#elif defined(IP_DONTFRAG)
	return setInt(descriptor, IPPROTO_IP, IP_DONTFRAG, doNotFragment);
#else
	(void)descriptor;
	(void)doNotFragment;
	errno = ENOPROTOOPT;
	return -1;
#endif
}

error cframework_net_SetDoNotFragment(SocketRef socket, bool doNotFragment) {
	Ensure(socket != nil);
	if (socket->family == net.IPv4) {
		return optionResult(doNotFragmentIPv4(socket->descriptor, doNotFragment));
	}
	(void)doNotFragmentIPv4(socket->descriptor, doNotFragment);
#if defined(IPV6_MTU_DISCOVER)
	return optionResult(setInt(socket->descriptor, IPPROTO_IPV6, IPV6_MTU_DISCOVER, doNotFragment ? IPV6_PMTUDISC_DO : IPV6_PMTUDISC_DONT));
#else
	return optionResult(setInt(socket->descriptor, IPPROTO_IPV6, IPV6_DONTFRAG, doNotFragment));
#endif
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
	Socket shape = {.family = group.Family};  // the group as its own family, not mapped
	socklen_t length = nativeAddress(&shape, group, &native);
	memcpy(&request.gr_group, &native, length);
	int level = group.Family == net.IPv4 ? IPPROTO_IP : IPPROTO_IPV6;
	return optionResult(setsockopt(socket->descriptor, level, join ? MCAST_JOIN_GROUP : MCAST_LEAVE_GROUP, &request, sizeof(request)));
}

error cframework_net_JoinGroup(SocketRef socket, Address group, uint32 interfaceIndex) { return membership(socket, group, interfaceIndex, true); }
error cframework_net_LeaveGroup(SocketRef socket, Address group, uint32 interfaceIndex) { return membership(socket, group, interfaceIndex, false); }

// IPv4 names the interface for sending by one of its addresses
static error interfaceIPv4Address(uint32 interfaceIndex, struct in_addr* address) {
	address->s_addr = htonl(INADDR_ANY);
	if (interfaceIndex == 0) {
		return nil;
	}
	struct ifaddrs* all;
	if (getifaddrs(&all) != 0) {
		return socketError(errno);
	}
	error err = net.ErrAddressNotAvailable;
	for (struct ifaddrs* entry = all; entry != nil; entry = entry->ifa_next) {
		if (entry->ifa_addr != nil && entry->ifa_addr->sa_family == AF_INET && if_nametoindex(entry->ifa_name) == interfaceIndex) {
			*address = ((struct sockaddr_in*)entry->ifa_addr)->sin_addr;
			err = nil;
			break;
		}
	}
	freeifaddrs(all);
	return err;
}

// the BSDs and macOS take IPv4's multicast TTL and loop as one byte; Linux takes a byte or an int
error cframework_net_SetMulticast(SocketRef socket, uint32 interfaceIndex, uint8 hops, bool loopback) {
	Ensure(socket != nil);
	Ensure(socket->kind == net.Udp);
	int descriptor = socket->descriptor;
	if (socket->family == net.IPv6) {
		unsigned int index = interfaceIndex;
		if (setsockopt(descriptor, IPPROTO_IPV6, IPV6_MULTICAST_IF, &index, sizeof(index)) != 0 ||
			setInt(descriptor, IPPROTO_IPV6, IPV6_MULTICAST_HOPS, hops) != 0 ||
			setInt(descriptor, IPPROTO_IPV6, IPV6_MULTICAST_LOOP, loopback) != 0) {
			return socketError(errno);
		}
		return nil;
	}
	struct in_addr through;
	error err = interfaceIPv4Address(interfaceIndex, &through);
	if (err != nil) {
		return err;
	}
	unsigned char ttl = hops;
	unsigned char loop = loopback;
	if (setsockopt(descriptor, IPPROTO_IP, IP_MULTICAST_IF, &through, sizeof(through)) != 0 ||
		setsockopt(descriptor, IPPROTO_IP, IP_MULTICAST_TTL, &ttl, sizeof(ttl)) != 0 ||
		setsockopt(descriptor, IPPROTO_IP, IP_MULTICAST_LOOP, &loop, sizeof(loop)) != 0) {
		return socketError(errno);
	}
	return nil;
}

// ~~~~ network interfaces

bool cframeworkSocketInterfaceIndex(string name, uint32Ref index);
usize cframeworkSocketInterfaceName(uint32 index, charArray into);
void cframeworkSortInterfaces(NetworkInterfaceListRef interfaces);

bool cframeworkSocketInterfaceIndex(string name, uint32Ref index) {
	char text[IF_NAMESIZE];
	if (name.Length >= sizeof(text) || memchr(name.Data, 0, name.Length) != nil) {
		return false;
	}
	memcpy(text, name.Data, name.Length);
	text[name.Length] = 0;
	*index = if_nametoindex(text);
	return *index != 0;
}

usize cframeworkSocketInterfaceName(uint32 index, charArray into) {
	char text[IF_NAMESIZE];
	if (if_indextoname(index, text) == nil) {
		return 0;
	}
	usize length = strlen(text);
	if (length > into.Length) {
		return 0;
	}
	memcpy(into.Data, text, length);
	return length;
}

static uint8 prefixLength(struct sockaddr const* mask, uint8 full) {
	if (mask == nil) {
		return full;
	}
	byte const* bytes = mask->sa_family == AF_INET6 ? ((struct sockaddr_in6 const*)mask)->sin6_addr.s6_addr
													: (byte const*)&((struct sockaddr_in const*)mask)->sin_addr;
	uint8 length = 0;
	for (uint8 i = 0; i < full / 8 && bytes[i] == 0xFF; i++) {
		length += 8;
	}
	if (length < full) {
		for (byte rest = bytes[length / 8]; rest & 0x80; rest = (byte)(rest << 1)) {
			length++;
		}
	}
	return length;
}

static bool sameName(struct ifaddrs const* a, struct ifaddrs const* b) { return strcmp(a->ifa_name, b->ifa_name) == 0; }

// the first entry with this entry's name: getifaddrs gives an interface's addresses as separate entries, in any order
static bool firstOfItsName(struct ifaddrs const* all, struct ifaddrs const* entry) {
	for (struct ifaddrs const* earlier = all; earlier != entry; earlier = earlier->ifa_next) {
		if (sameName(earlier, entry)) {
			return false;
		}
	}
	return true;
}

static bool isIP(struct ifaddrs const* entry) {
	return entry->ifa_addr != nil && (entry->ifa_addr->sa_family == AF_INET || entry->ifa_addr->sa_family == AF_INET6);
}

static void hardwareAddress(struct ifaddrs const* entry, NetworkInterface* adapter) {
	if (entry->ifa_addr == nil) {
		return;
	}
#if defined(cframework_os_linux)
	if (entry->ifa_addr->sa_family == AF_PACKET) {
		struct sockaddr_ll const* link = (struct sockaddr_ll const*)entry->ifa_addr;
		if (link->sll_halen <= sizeof(adapter->HardwareAddress)) {
			memcpy(adapter->HardwareAddress, link->sll_addr, link->sll_halen);
			adapter->HardwareAddressLength = link->sll_halen;
		}
	}
#else
	if (entry->ifa_addr->sa_family == AF_LINK) {
		struct sockaddr_dl const* link = (struct sockaddr_dl const*)entry->ifa_addr;
		if (link->sdl_alen <= sizeof(adapter->HardwareAddress)) {
			memcpy(adapter->HardwareAddress, LLADDR(link), link->sdl_alen);
			adapter->HardwareAddressLength = link->sdl_alen;
		}
	}
#endif
}

static InterfaceAddress interfaceAddress(struct ifaddrs const* entry, uint32 index) {
	InterfaceAddress address = {addressOf(entry->ifa_addr), 0};
	address.Address.Port = 0;
	if (address.Address.Family == net.IPv4) {
		address.PrefixLength = prefixLength(entry->ifa_netmask, 32);
		return address;
	}
	address.PrefixLength = prefixLength(entry->ifa_netmask, 128);
	byteRef bytes = address.Address.Bytes;
	if (bytes[0] == 0xFE && (bytes[1] & 0xC0) == 0x80) {
		// link-local: the BSDs and macOS hide the scope in the third and fourth bytes (the KAME stack's way)
		bytes[2] = 0;
		bytes[3] = 0;
		address.Address.Scope = index;
	}
	return address;
}

error cframework_net_ReadInterfaces(AllocatorRef allocator, NetworkInterfaceListingRef listing) {
	Ensure(allocator != nil);
	Ensure(listing != nil);
	*listing = (NetworkInterfaceListing){};
	struct ifaddrs* all;
	if (getifaddrs(&all) != 0) {
		return socketError(errno);
	}
	// counted first, so the lists never grow and the views into them stay put
	usize interfaces = 0;
	usize addresses = 0;
	usize nameBytes = 0;
	for (struct ifaddrs* entry = all; entry != nil; entry = entry->ifa_next) {
		if (firstOfItsName(all, entry)) {
			interfaces++;
			nameBytes += strlen(entry->ifa_name);
		}
		addresses += isIP(entry);
	}
	NetworkInterfaceListing made = {
		NetworkInterfaceListNew(allocator, (ListOptions){.Capacity = interfaces + 1}),
		InterfaceAddressListNew(allocator, (ListOptions){.Capacity = addresses + 1}),
		charListNew(allocator, (ListOptions){.Capacity = nameBytes + 1}),
	};
	error err = nil;
	if (made.Interfaces.Capacity <= interfaces || made.addresses.Capacity <= addresses || made.names.Capacity <= nameBytes) {
		err = errors.OutOfMemory;
	}
	int probe = err == nil ? socket(AF_INET, SOCK_DGRAM, 0) : -1;	// for asking each interface's MTU
	for (struct ifaddrs* entry = all; err == nil && entry != nil; entry = entry->ifa_next) {
		if (!firstOfItsName(all, entry)) {
			continue;
		}
		usize nameLength = strlen(entry->ifa_name);
		NetworkInterface adapter = {};
		adapter.Name = (string){made.names.Data + made.names.Length, nameLength};
		adapter.Index = if_nametoindex(entry->ifa_name);
		adapter.Up = (entry->ifa_flags & IFF_UP) != 0 && (entry->ifa_flags & IFF_RUNNING) != 0;
		adapter.Loopback = (entry->ifa_flags & IFF_LOOPBACK) != 0;
		struct ifreq request;
		memset(&request, 0, sizeof(request));
		if (probe >= 0 && nameLength < sizeof(request.ifr_name)) {
			memcpy(request.ifr_name, entry->ifa_name, nameLength);
			if (ioctl(probe, SIOCGIFMTU, &request) == 0) {
				adapter.Mtu = (uint32)request.ifr_mtu;
			}
		}
		usize first = made.addresses.Length;
		for (struct ifaddrs* same = entry; err == nil && same != nil; same = same->ifa_next) {
			if (!sameName(same, entry)) {
				continue;
			}
			if (isIP(same)) {
				err = append(&made.addresses, interfaceAddress(same, adapter.Index));
			} else if (!adapter.Loopback) {
				hardwareAddress(same, &adapter);
			}
		}
		adapter.Addresses = (InterfaceAddressArrayMC){made.addresses.Data + first, made.addresses.Length - first};
		err = err != nil ? err : cframeworkListAppendMany(&made.names, sizeof(made.names), entry->ifa_name, nameLength, 1, false, nil, cframeworkAllocationHere);
		err = err != nil ? err : append(&made.Interfaces, adapter);
	}
	if (probe >= 0) {
		closeDescriptor(probe);
	}
	freeifaddrs(all);
	if (err != nil) {
		net.DeleteInterfaceListing(&made);
		return err;
	}
	cframeworkSortInterfaces(&made.Interfaces);
	*listing = made;
	return nil;
}

#endif
