// pipe2 (glibc hides it in strict C99); asked for before any system header
#define _GNU_SOURCE

#include <cframework/chrono>
#include <cframework/concurrency/atomic>
#include <cframework/concurrency/eventloop>
#include <cframework/concurrency/locks>

#include "loop.h"

#if defined(cframework_os_unix)

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <poll.h>
#include <signal.h>
#include <unistd.h>

// The backend: epoll on Linux, kqueue on macOS and FreeBSD, poll() elsewhere and when the fallbacks are tested.
// Every watch is told to the OS once, when made; changing what it wants only switches it (epoll_ctl MOD, kqueue's
// enable and disable), which needs no memory, so a change cannot fail. A watch that wants nothing stays registered
// on epoll as edge-triggered with no events, so a hang-up or an error on an idle socket is reported once, not at
// every wait.
//
// Another thread wakes the loop through an eventfd (Linux) or a pipe. Signals reach the loop through one pipe for
// the whole process, made when signals are first watched and kept: the handler writes the signal's number into it,
// which is all a signal handler may safely do, and the loop that owns the signals reads it.

#if defined(cframework_test_fallbacks)
#define loopPoll
#elif defined(cframework_os_linux)
#define loopEpoll
#include <sys/epoll.h>
#include <sys/eventfd.h>
#elif defined(cframework_os_darwin) || defined(cframework_os_freebsd)
#define loopKqueue
#include <sys/event.h>
#else
#define loopPoll
#endif

enum {
	eventBatch = 64,  // events taken from the OS per wait
};

struct ReadyWatch {
	EventLoopRef loop;
	int descriptor;
	Readiness wanted;
	ReadyCode code;
	pointer context;
	ReadyWatchRefRef owner;
	bool deleted;  // deleted while callbacks ran: freed once they have
	ReadyWatchRef next;
	ReadyWatchRef previous;
};

struct cframeworkBackend {
	int queue;	   // epoll's or kqueue's; -1 for poll()
	int wakeRead;  // the eventfd, or the pipe's read end
	int wakeWrite;
	ReadyWatchRef watches;	// deleted ones too, until swept
	usize wanting;			// watches that want something
	usize signalsOn;		// signals this loop watches; while there are any, it reads the signal pipe
	// poll()'s: what it is given, rebuilt when something changed
	bool dirty;
	struct pollfd* polled;
	ReadyWatchRef* polledWatches;  // nil for the wake-up and signal pipes
	usize polledCount;
	usize polledRoom;
};

static byte wakeMarker;	   // what the OS hands back for the wake-up
static byte signalMarker;  // and for the signal pipe

static int const signalNumbers[signalKinds] = {SIGTERM, SIGINT, SIGHUP};

static void closeDescriptor(int descriptor) {
	if (descriptor >= 0) {
		close(descriptor);
	}
}

#if !defined(loopKqueue)	 // kqueue takes nanoseconds
static int milliseconds(Duration timeout) {
	Duration rounded = (timeout + chrono.Millisecond - 1) / chrono.Millisecond;  // never early: a timer is due when the wait ends
	return rounded > INT_MAX ? INT_MAX : (int)rounded;
}
#endif

// non-blocking and close-on-exec at once where the OS can (Linux, FreeBSD); macOS spawns with
// POSIX_SPAWN_CLOEXEC_DEFAULT, so the moment between does not leak them
static int makePipe(int ends[2]) {
#if defined(cframework_os_linux) || defined(cframework_os_freebsd)
	int made = pipe2(ends, O_CLOEXEC | O_NONBLOCK);
	if (made == 0 || errno != ENOSYS) {
		return made;  // done, or failed for a reason other than the kernel's age
	}
#endif
	if (pipe(ends) != 0) {	// macOS; and Linux before 2.6.27, which has no pipe2
		return -1;
	}
	for (int i = 0; i < 2; i++) {
		fcntl(ends[i], F_SETFD, FD_CLOEXEC);
		fcntl(ends[i], F_SETFL, fcntl(ends[i], F_GETFL) | O_NONBLOCK);
	}
	return 0;
}

static void drain(int descriptor) {
	byte bytes[64];
	for (;;) {
		ssize_t count = read(descriptor, bytes, sizeof(bytes));
		if (count <= 0 && !(count < 0 && errno == EINTR)) {
			return;	 // empty (EAGAIN): everything is read
		}
	}
}

// ~~~~ telling the OS

// the wake-up or signal pipe, for reading
static int listenTo(cframeworkBackend* backend, int descriptor, pointer marker, bool on) {
#if defined(loopEpoll)
	struct epoll_event event = {EPOLLIN, {.ptr = marker}};
	return epoll_ctl(backend->queue, on ? EPOLL_CTL_ADD : EPOLL_CTL_DEL, descriptor, &event);
#elif defined(loopKqueue)
	struct kevent change;
	EV_SET(&change, descriptor, EVFILT_READ, on ? EV_ADD : EV_DELETE, 0, 0, marker);
	return kevent(backend->queue, &change, 1, nil, 0, nil);
#else
	(void)descriptor;
	(void)marker;
	(void)on;
	backend->dirty = true;
	return 0;
#endif
}

static int watchFirst(cframeworkBackend* backend, ReadyWatchRef watch) {
#if defined(loopEpoll)
	struct epoll_event event = {EPOLLET, {.ptr = watch}};  // nothing yet; watchSwitch says what
	return epoll_ctl(backend->queue, EPOLL_CTL_ADD, watch->descriptor, &event);
#elif defined(loopKqueue)
	struct kevent changes[2];
	EV_SET(&changes[0], watch->descriptor, EVFILT_READ, EV_ADD | EV_DISABLE, 0, 0, watch);
	EV_SET(&changes[1], watch->descriptor, EVFILT_WRITE, EV_ADD | EV_DISABLE, 0, 0, watch);
	return kevent(backend->queue, changes, 2, nil, 0, nil);
#else
	(void)watch;
	backend->dirty = true;
	return 0;
#endif
}

static int watchSwitch(cframeworkBackend* backend, ReadyWatchRef watch) {
	Readiness wanted = watch->wanted;
#if defined(loopEpoll)
	uint32 events = wanted == 0 ? (uint32)EPOLLET : 0;
	events |= (wanted & eventloop.ReadyToRead) != 0 ? (uint32)(EPOLLIN | EPOLLRDHUP) : 0;
	events |= (wanted & eventloop.ReadyToWrite) != 0 ? (uint32)EPOLLOUT : 0;
	struct epoll_event event = {events, {.ptr = watch}};
	return epoll_ctl(backend->queue, EPOLL_CTL_MOD, watch->descriptor, &event);
#elif defined(loopKqueue)
	struct kevent changes[2];
	EV_SET(&changes[0], watch->descriptor, EVFILT_READ, (wanted & eventloop.ReadyToRead) != 0 ? EV_ENABLE : EV_DISABLE, 0, 0, watch);
	EV_SET(&changes[1], watch->descriptor, EVFILT_WRITE, (wanted & eventloop.ReadyToWrite) != 0 ? EV_ENABLE : EV_DISABLE, 0, 0, watch);
	return kevent(backend->queue, changes, 2, nil, 0, nil);
#else
	(void)wanted;
	(void)watch;
	backend->dirty = true;
	return 0;
#endif
}

// fails harmlessly when the descriptor is closed already (an arena closing a socket after its watch)
static void watchForget(cframeworkBackend* backend, ReadyWatchRef watch) {
#if defined(loopEpoll)
	struct epoll_event event = {0, {.ptr = watch}};
	(void)epoll_ctl(backend->queue, EPOLL_CTL_DEL, watch->descriptor, &event);
#elif defined(loopKqueue)
	struct kevent changes[2];
	EV_SET(&changes[0], watch->descriptor, EVFILT_READ, EV_DELETE, 0, 0, watch);
	EV_SET(&changes[1], watch->descriptor, EVFILT_WRITE, EV_DELETE, 0, 0, watch);
	(void)kevent(backend->queue, changes, 2, nil, 0, nil);
#else
	(void)watch;
	backend->dirty = true;
#endif
}

// ~~~~ the backend

error cframeworkBackendNew(EventLoopRef loop) {
	cframeworkBackend* backend = cframeworkAllocate(loop->allocator, 1, sizeof(cframeworkBackend), alignof(cframeworkBackend), cframeworkAllocationHere);
	if (backend == nil) {
		return errors.OutOfMemory;
	}
	backend->queue = -1;
	backend->wakeRead = -1;
	backend->wakeWrite = -1;
	bool made;
#if defined(loopEpoll)
	// Linux 2.6.27 brought epoll_create1 and eventfd's flags; older kernels (devices' SDKs from before 2009) get
	// epoll_create and a pipe, which musl's own fallbacks do not cover
	backend->queue = epoll_create1(EPOLL_CLOEXEC);
	if (backend->queue < 0 && (errno == ENOSYS || errno == EINVAL)) {
		backend->queue = epoll_create(1);
		if (backend->queue >= 0) {
			fcntl(backend->queue, F_SETFD, FD_CLOEXEC);
		}
	}
	backend->wakeRead = eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK);
	backend->wakeWrite = backend->wakeRead;
	int ends[2];
	if (backend->wakeRead < 0 && makePipe(ends) == 0) {
		backend->wakeRead = ends[0];  // a wake-up writes 8 bytes either way, and a drain reads whatever is there
		backend->wakeWrite = ends[1];
	}
	made = backend->queue >= 0 && backend->wakeRead >= 0;
#else
	int ends[2];
	made = makePipe(ends) == 0;
	if (made) {
		backend->wakeRead = ends[0];
		backend->wakeWrite = ends[1];
	}
#if defined(loopKqueue)
	backend->queue = kqueue();
	made = made && backend->queue >= 0 && fcntl(backend->queue, F_SETFD, FD_CLOEXEC) == 0;
#endif
#endif
	made = made && listenTo(backend, backend->wakeRead, &wakeMarker, true) == 0;
	if (!made) {
		closeDescriptor(backend->queue);
		closeDescriptor(backend->wakeRead);
		if (backend->wakeWrite != backend->wakeRead) {
			closeDescriptor(backend->wakeWrite);
		}
		cframeworkFree(loop->allocator, backend, 1, sizeof(cframeworkBackend), alignof(cframeworkBackend), cframeworkAllocationHere);
		return errors.System;
	}
	backend->dirty = true;
	loop->backend = backend;
	return nil;
}

static void freeWatch(ReadyWatchRef watch) {
	cframeworkFree(watch->loop->allocator, watch, 1, sizeof(ReadyWatch), alignof(ReadyWatch), cframeworkAllocationHere);
}

void cframeworkBackendDelete(EventLoopRef loop) {
	cframeworkBackend* backend = loop->backend;
	if (backend == nil) {
		return;
	}
	while (backend->watches != nil) {
		ReadyWatchRef watch = backend->watches;
		backend->watches = watch->next;
		if (!watch->deleted) {
			*watch->owner = nil;
		}
		freeWatch(watch);
	}
	closeDescriptor(backend->queue);
	closeDescriptor(backend->wakeRead);
	if (backend->wakeWrite != backend->wakeRead) {
		closeDescriptor(backend->wakeWrite);
	}
	AllocatorRef allocator = loop->allocator;
	cframeworkFree(allocator, backend->polled, backend->polledRoom, sizeof(struct pollfd), alignof(struct pollfd), cframeworkAllocationHere);
	cframeworkFree(allocator, backend->polledWatches, backend->polledRoom, sizeof(ReadyWatchRef), alignof(ReadyWatchRef), cframeworkAllocationHere);
	cframeworkFree(allocator, backend, 1, sizeof(cframeworkBackend), alignof(cframeworkBackend), cframeworkAllocationHere);
	loop->backend = nil;
}

bool cframeworkBackendWanting(EventLoopRef loop) { return loop->backend->wanting > 0; }

void cframeworkBackendWake(EventLoopRef loop) {
	cframeworkBackend* backend = loop->backend;
#if defined(loopEpoll)
	uint64 one = 1;
	(void)!write(backend->wakeWrite, &one, sizeof(one));  // full means it is awake already
#else
	byte one = 1;
	(void)!write(backend->wakeWrite, &one, 1);
#endif
}

void cframeworkBackendSweep(EventLoopRef loop) {
	cframeworkBackend* backend = loop->backend;
	for (ReadyWatchRef watch = backend->watches; watch != nil;) {
		ReadyWatchRef next = watch->next;
		if (watch->deleted) {
			if (watch->previous != nil) {
				watch->previous->next = watch->next;
			} else {
				backend->watches = watch->next;
			}
			if (watch->next != nil) {
				watch->next->previous = watch->previous;
			}
			freeWatch(watch);
		}
		watch = next;
	}
}

// ~~~~ ready watches

ReadyWatchRef cframeworkNewReadyWatch(EventLoopRef loop, uintptr handle, Readiness wanted, ReadyCode code, pointer context,
								   ReadyWatchRefRef owner) {
	Ensure(loop != nil);
	Ensure(code != nil);
	Ensure(owner != nil);
	Ensure((wanted & ~(eventloop.ReadyToRead | eventloop.ReadyToWrite)) == 0);
	cframeworkBackend* backend = loop->backend;
	ReadyWatchRef watch = cframeworkAllocate(loop->allocator, 1, sizeof(ReadyWatch), alignof(ReadyWatch), cframeworkAllocationHere);
	if (watch == nil) {
		return nil;
	}
	watch->loop = loop;
	watch->descriptor = (int)handle;
	watch->code = code;
	watch->context = context;
	watch->owner = owner;
	if (watchFirst(backend, watch) != 0) {
		freeWatch(watch);
		return nil;	 // out of memory, or the OS's limit of watched descriptors
	}
	watch->wanted = wanted;
	if (wanted != 0) {
		(void)watchSwitch(backend, watch);	// registered already: it needs nothing more
		backend->wanting++;
	}
	watch->next = backend->watches;
	if (watch->next != nil) {
		watch->next->previous = watch;
	}
	backend->watches = watch;
	*owner = watch;
	return watch;
}

void cframeworkReadyWatchChange(ReadyWatchRef watch, Readiness wanted) {
	Ensure(watch != nil && !watch->deleted);
	Ensure((wanted & ~(eventloop.ReadyToRead | eventloop.ReadyToWrite)) == 0);
	cframeworkBackend* backend = watch->loop->backend;
	if (watch->wanted == 0 && wanted != 0) {
		backend->wanting++;
	} else if (watch->wanted != 0 && wanted == 0) {
		backend->wanting--;
	}
	watch->wanted = wanted;
	if (watchSwitch(backend, watch) != 0) {
		Panic("the OS no longer knows a watched descriptor: it was closed while watched");
	}
}

void cframeworkDeleteReadyWatch(ReadyWatchRefRef watch) {
	Ensure(watch != nil);
	ReadyWatchRef deleting = *watch;
	if (deleting == nil) {
		return;
	}
	Ensure(!deleting->deleted);
	EventLoopRef loop = deleting->loop;
	cframeworkBackend* backend = loop->backend;
	watchForget(backend, deleting);
	if (deleting->wanted != 0) {
		backend->wanting--;
	}
	*deleting->owner = nil;
	*watch = nil;
	deleting->deleted = true;
	if (loop->running) {
		loop->sweep = true;	 // an event for it may still be in hand this round
	} else {
		cframeworkBackendSweep(loop);
	}
}

// ~~~~ signals

static int signalPipe[2] = {-1, -1};  // made once, kept for the life of the process
static Once signalPipeMade;
static AtomicPointer signalOwner;  // the loop that watches signals
static struct sigaction signalsBefore[signalKinds];

static error makeSignalPipe(void) { return makePipe(signalPipe) == 0 ? nil : errors.System; }

static void onSignal(int number) {
	int saved = errno;
	byte which = number == SIGTERM ? eventloop.SignalTerminate : number == SIGINT ? eventloop.SignalInterrupt : eventloop.SignalHangUp;
	(void)!write(signalPipe[1], &which, 1);	 // full: the loop has signals to read already
	errno = saved;
}

error cframeworkBackendSignals(EventLoopRef loop, Signal signal, bool watch) {
	cframeworkBackend* backend = loop->backend;
	int number = signalNumbers[signal];
	if (!watch) {
		sigaction(number, &signalsBefore[signal], nil);
		if (--backend->signalsOn == 0) {
			(void)listenTo(backend, signalPipe[0], &signalMarker, false);
			atomic.StorePointer(&signalOwner, nil);
		}
		return nil;
	}
	if (atomic.LoadPointer(&signalOwner) != loop && !atomic.CompareAndSwapPointer(&signalOwner, nil, loop)) {
		return errors.AlreadyExists;
	}
	if (backend->signalsOn == 0) {
		if (locks.RunOnce(&signalPipeMade, makeSignalPipe) != nil || listenTo(backend, signalPipe[0], &signalMarker, true) != 0) {
			atomic.StorePointer(&signalOwner, nil);
			return errors.System;
		}
		drain(signalPipe[0]);  // what came while no loop had the signals
	}
	struct sigaction action;
	memset(&action, 0, sizeof(action));
	action.sa_handler = onSignal;
	sigemptyset(&action.sa_mask);
	action.sa_flags = SA_RESTART;
	sigaction(number, &action, &signalsBefore[signal]);
	backend->signalsOn++;
	return nil;
}

static void readSignals(EventLoopRef loop) {
	byte which[64];
	for (;;) {
		ssize_t count = read(signalPipe[0], which, sizeof(which));
		if (count < 0 && errno == EINTR) {
			continue;
		}
		if (count <= 0) {
			return;
		}
		for (ssize_t i = 0; i < count; i++) {
			if (which[i] < signalKinds) {
				cframeworkLoopSignal(loop, (Signal)which[i]);
			}
		}
	}
}

// ~~~~ waiting

static void deliver(ReadyWatchRef watch, Readiness ready) {
	ready &= watch->wanted;
	if (!watch->deleted && ready != 0) {
		cframeworkLoopReady(watch->code, watch->context, ready);
	}
}

static void woken(EventLoopRef loop) {
	drain(loop->backend->wakeRead);
	atomic.StoreBool(&loop->woken, false);
}

#if defined(loopEpoll)

error cframeworkBackendWait(EventLoopRef loop, Duration timeout, bool forever) {
	struct epoll_event events[eventBatch];
	int count = epoll_wait(loop->backend->queue, events, eventBatch, forever ? -1 : milliseconds(timeout));
	if (count < 0) {
		return errno == EINTR ? nil : errors.System;
	}
	for (int i = 0; i < count && !atomic.LoadBool(&loop->stopping); i++) {
		pointer data = events[i].data.ptr;
		uint32 got = events[i].events;
		if (data == &wakeMarker) {
			woken(loop);
		} else if (data == &signalMarker) {
			readSignals(loop);
		} else {
			Readiness ready = 0;
			if ((got & (EPOLLIN | EPOLLRDHUP | EPOLLHUP | EPOLLERR)) != 0) {
				ready |= eventloop.ReadyToRead;
			}
			if ((got & (EPOLLOUT | EPOLLHUP | EPOLLERR)) != 0) {
				ready |= eventloop.ReadyToWrite;
			}
			deliver(data, ready);
		}
	}
	return nil;
}

#elif defined(loopKqueue)

error cframeworkBackendWait(EventLoopRef loop, Duration timeout, bool forever) {
	struct kevent events[eventBatch];
	struct timespec limit = {(time_t)(timeout / chrono.Second), (long)(timeout % chrono.Second)};
	int count = kevent(loop->backend->queue, nil, 0, events, eventBatch, forever ? nil : &limit);
	if (count < 0) {
		return errno == EINTR ? nil : errors.System;
	}
	for (int i = 0; i < count && !atomic.LoadBool(&loop->stopping); i++) {
		pointer data = (pointer)events[i].udata;
		if (data == &wakeMarker) {
			woken(loop);
		} else if (data == &signalMarker) {
			readSignals(loop);
		} else if ((events[i].flags & EV_ERROR) == 0) {
			deliver(data, events[i].filter == EVFILT_READ ? eventloop.ReadyToRead : eventloop.ReadyToWrite);	 // EV_EOF shows as ready
		}
	}
	return nil;
}

#else

// what poll() is given: the wake-up, the signal pipe while signals are watched, then every watch that wants something
static error rebuild(EventLoopRef loop) {
	cframeworkBackend* backend = loop->backend;
	usize count = 2;
	for (ReadyWatchRef watch = backend->watches; watch != nil; watch = watch->next) {
		count += !watch->deleted && watch->wanted != 0;
	}
	if (count > backend->polledRoom) {
		usize room = count * 2;
		struct pollfd* polled = cframeworkAllocate(loop->allocator, room, sizeof(struct pollfd), alignof(struct pollfd), cframeworkAllocationHere);
		ReadyWatchRef* watches = cframeworkAllocate(loop->allocator, room, sizeof(ReadyWatchRef), alignof(ReadyWatchRef), cframeworkAllocationHere);
		if (polled == nil || watches == nil) {
			cframeworkFree(loop->allocator, polled, room, sizeof(struct pollfd), alignof(struct pollfd), cframeworkAllocationHere);
			cframeworkFree(loop->allocator, watches, room, sizeof(ReadyWatchRef), alignof(ReadyWatchRef), cframeworkAllocationHere);
			return errors.OutOfMemory;
		}
		cframeworkFree(loop->allocator, backend->polled, backend->polledRoom, sizeof(struct pollfd), alignof(struct pollfd), cframeworkAllocationHere);
		cframeworkFree(loop->allocator, backend->polledWatches, backend->polledRoom, sizeof(ReadyWatchRef), alignof(ReadyWatchRef),
					cframeworkAllocationHere);
		backend->polled = polled;
		backend->polledWatches = watches;
		backend->polledRoom = room;
	}
	usize at = 0;
	backend->polled[at] = (struct pollfd){backend->wakeRead, POLLIN, 0};
	backend->polledWatches[at++] = nil;
	if (backend->signalsOn > 0) {
		backend->polled[at] = (struct pollfd){signalPipe[0], POLLIN, 0};
		backend->polledWatches[at++] = nil;
	}
	for (ReadyWatchRef watch = backend->watches; watch != nil; watch = watch->next) {
		if (!watch->deleted && watch->wanted != 0) {
			short events = (short)(((watch->wanted & eventloop.ReadyToRead) != 0 ? POLLIN : 0) | ((watch->wanted & eventloop.ReadyToWrite) != 0 ? POLLOUT : 0));
			backend->polled[at] = (struct pollfd){watch->descriptor, events, 0};
			backend->polledWatches[at++] = watch;
		}
	}
	backend->polledCount = at;
	backend->dirty = false;
	return nil;
}

error cframeworkBackendWait(EventLoopRef loop, Duration timeout, bool forever) {
	cframeworkBackend* backend = loop->backend;
	if (backend->dirty) {
		error err = rebuild(loop);
		if (err != nil) {
			return err;
		}
	}
	int count = poll(backend->polled, (nfds_t)backend->polledCount, forever ? -1 : milliseconds(timeout));
	if (count < 0) {
		return errno == EINTR ? nil : errors.System;
	}
	for (usize i = 0; i < backend->polledCount && count > 0 && !atomic.LoadBool(&loop->stopping); i++) {
		short got = backend->polled[i].revents;
		if (got == 0) {
			continue;
		}
		count--;
		ReadyWatchRef watch = backend->polledWatches[i];
		if (watch == nil) {
			if (backend->polled[i].fd == backend->wakeRead) {
				woken(loop);
			} else {
				readSignals(loop);
			}
			continue;
		}
		Readiness ready = 0;
		if ((got & (POLLIN | POLLHUP | POLLERR | POLLNVAL)) != 0) {
			ready |= eventloop.ReadyToRead;
		}
		if ((got & (POLLOUT | POLLHUP | POLLERR | POLLNVAL)) != 0) {
			ready |= eventloop.ReadyToWrite;
		}
		deliver(watch, ready);
	}
	return nil;
}

#endif

#endif
