#define WIN32_LEAN_AND_MEAN
#define UNICODE

#include <cframework/chrono>
#include <cframework/concurrency/atomic>
#include <cframework/concurrency/eventloop>

#include "loop.h"

#if defined(cframework_os_windows)

// winsock2.h comes before windows.h
#include <winsock2.h>
#include <windows.h>
#include <winternl.h>  // NtCreateFile, NtDeviceIoControlFile
#include <mswsock.h>   // SIO_BASE_HANDLE

#include <limits.h>
#include <stddef.h>	 // offsetof

// Readiness the way Rust's mio and wepoll find it: the AFD driver, which is under every Winsock socket, answers a
// poll request (IOCTL_AFD_POLL) when the socket is ready, through a completion port the loop waits on. A poll is
// answered once, so after each answer the loop asks again while the watch still wants something, which makes the
// watches level-triggered as on unix. A poll's record must stay until its answer arrives, so a watch deleted while
// one is out is cancelled and freed only once the cancellation comes back; DeleteEventLoop waits for those.
//
// Other threads wake the loop with a completion of their own. Signals are the console's events (Ctrl-C, closing
// the window, ...), which Windows hands to a handler on a thread of its own; the handler posts them to the loop.

enum {
	completionBatch = 64,
	keyAfd = 0,	 // the completion keys: a poll's answer, a wake-up, a signal
	keyWake = 1,
	keySignal = 2,
	ioctlAfdPoll = 0x00012024,
	afdReceive = 0x0001,
	afdSend = 0x0004,
	afdDisconnect = 0x0008,
	afdAbort = 0x0010,
	afdLocalClose = 0x0020,
	afdAccept = 0x0080,
	afdConnectFail = 0x0100,
};

#define statusPending ((NTSTATUS)0x00000103)
#define statusCancelled ((NTSTATUS)0xC0000120)

// ntdll's, which no header declares
NTSTATUS NTAPI NtCancelIoFileEx(HANDLE file, PIO_STATUS_BLOCK request, PIO_STATUS_BLOCK status);

typedef struct {
	HANDLE Handle;
	ULONG Events;
	NTSTATUS Status;
} AfdPollHandle;

typedef struct {
	LARGE_INTEGER Timeout;
	ULONG NumberOfHandles;
	ULONG Exclusive;
	AfdPollHandle Handles[1];
} AfdPoll;

struct ReadyWatch {
	EventLoopRef loop;
	HANDLE base;  // the socket as the AFD driver knows it, beneath any layered providers
	Readiness wanted;
	Readiness asked;  // what the poll out now asks for
	ReadyCode code;
	pointer context;
	ReadyWatchRefRef owner;
	bool deleted;
	bool pending;  // a poll is out: this record must stay until its answer arrives
	bool cancelling;
	IO_STATUS_BLOCK status;
	AfdPoll poll;
	ReadyWatchRef next;
	ReadyWatchRef previous;
};

struct cframeworkBackend {
	HANDLE port;  // the completion port the loop waits on
	HANDLE afd;	  // the AFD driver, through which every poll goes
	ReadyWatchRef watches;
	usize wanting;
	usize pending;
	usize signalsOn;
};

static DWORD milliseconds(Duration timeout) {
	Duration rounded = (timeout + chrono.Millisecond - 1) / chrono.Millisecond;  // never early: a timer is due when the wait ends
	return rounded >= INFINITE ? INFINITE - 1 : (DWORD)rounded;
}

// ~~~~ the backend

error cframeworkBackendNew(EventLoopRef loop) {
	cframeworkBackend* backend = cframeworkAllocate(loop->allocator, 1, sizeof(cframeworkBackend), alignof(cframeworkBackend), cframeworkAllocationHere);
	if (backend == nil) {
		return errors.OutOfMemory;
	}
	static wchar_t const name[] = L"\\Device\\Afd\\cframework";
	UNICODE_STRING text = {sizeof(name) - sizeof(wchar_t), sizeof(name), (PWSTR)name};
	OBJECT_ATTRIBUTES attributes = {.Length = sizeof(OBJECT_ATTRIBUTES), .ObjectName = &text};
	IO_STATUS_BLOCK opened;
	backend->port = CreateIoCompletionPort(INVALID_HANDLE_VALUE, nil, 0, 1);
	backend->afd = INVALID_HANDLE_VALUE;
	bool made = backend->port != nil &&
				NtCreateFile(&backend->afd, SYNCHRONIZE, &attributes, &opened, nil, 0, FILE_SHARE_READ | FILE_SHARE_WRITE, FILE_OPEN, 0, nil, 0) == 0 &&
				CreateIoCompletionPort(backend->afd, backend->port, keyAfd, 0) != nil &&
				SetFileCompletionNotificationModes(backend->afd, FILE_SKIP_SET_EVENT_ON_HANDLE);
	if (!made) {
		if (backend->afd != INVALID_HANDLE_VALUE && backend->afd != nil) {
			CloseHandle(backend->afd);
		}
		if (backend->port != nil) {
			CloseHandle(backend->port);
		}
		cframeworkFree(loop->allocator, backend, 1, sizeof(cframeworkBackend), alignof(cframeworkBackend), cframeworkAllocationHere);
		return errors.System;
	}
	loop->backend = backend;
	return nil;
}

static void freeWatch(ReadyWatchRef watch) {
	cframeworkFree(watch->loop->allocator, watch, 1, sizeof(ReadyWatch), alignof(ReadyWatch), cframeworkAllocationHere);
}

static void cancel(cframeworkBackend* backend, ReadyWatchRef watch) {
	if (watch->pending && !watch->cancelling) {
		IO_STATUS_BLOCK cancelled;
		(void)NtCancelIoFileEx(backend->afd, &watch->status, &cancelled);	// not found: its answer is on its way already
		watch->cancelling = true;
	}
}

// a poll's answer: the record is free again; what it says is for the caller
static ReadyWatchRef answered(cframeworkBackend* backend, OVERLAPPED_ENTRY const* entry) {
	ReadyWatchRef watch = (ReadyWatchRef)((byte*)entry->lpOverlapped - offsetof(ReadyWatch, status));
	watch->pending = false;
	watch->cancelling = false;
	backend->pending--;
	return watch;
}

void cframeworkBackendDelete(EventLoopRef loop) {
	cframeworkBackend* backend = loop->backend;
	if (backend == nil) {
		return;
	}
	for (ReadyWatchRef watch = backend->watches; watch != nil; watch = watch->next) {
		cancel(backend, watch);
	}
	while (backend->pending > 0) {	// the OS writes into the records until it has answered
		OVERLAPPED_ENTRY entries[completionBatch];
		ULONG count = 0;
		if (!GetQueuedCompletionStatusEx(backend->port, entries, completionBatch, &count, INFINITE, FALSE)) {
			break;
		}
		for (ULONG i = 0; i < count; i++) {
			if (entries[i].lpCompletionKey == keyAfd && entries[i].lpOverlapped != nil) {
				(void)answered(backend, &entries[i]);
			}
		}
	}
	while (backend->watches != nil) {
		ReadyWatchRef watch = backend->watches;
		backend->watches = watch->next;
		if (!watch->deleted) {
			*watch->owner = nil;
		}
		freeWatch(watch);
	}
	CloseHandle(backend->afd);
	CloseHandle(backend->port);
	cframeworkFree(loop->allocator, backend, 1, sizeof(cframeworkBackend), alignof(cframeworkBackend), cframeworkAllocationHere);
	loop->backend = nil;
}

bool cframeworkBackendWanting(EventLoopRef loop) { return loop->backend->wanting > 0; }

void cframeworkBackendWake(EventLoopRef loop) { PostQueuedCompletionStatus(loop->backend->port, 0, keyWake, nil); }

// frees the deleted watches whose polls have been answered
void cframeworkBackendSweep(EventLoopRef loop) {
	cframeworkBackend* backend = loop->backend;
	for (ReadyWatchRef watch = backend->watches; watch != nil;) {
		ReadyWatchRef next = watch->next;
		if (watch->deleted && !watch->pending) {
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

static HANDLE baseSocket(SOCKET socket) {
	SOCKET base = INVALID_SOCKET;
	DWORD bytes = 0;
	if (WSAIoctl(socket, SIO_BASE_HANDLE, nil, 0, &base, sizeof(base), &bytes, nil, nil) == 0 && base != INVALID_SOCKET) {
		return (HANDLE)base;
	}
	if (WSAIoctl(socket, SIO_BSP_HANDLE_POLL, nil, 0, &base, sizeof(base), &bytes, nil, nil) == 0 && base != INVALID_SOCKET) {
		return (HANDLE)base;
	}
	return (HANDLE)socket;
}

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
	watch->base = baseSocket((SOCKET)handle);
	watch->wanted = wanted;
	watch->code = code;
	watch->context = context;
	watch->owner = owner;
	watch->next = backend->watches;
	if (watch->next != nil) {
		watch->next->previous = watch;
	}
	backend->watches = watch;
	backend->wanting += wanted != 0;
	*owner = watch;
	return watch;  // its first poll goes out when the loop next waits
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
	watch->wanted = wanted;	 // the poll out now is asked again before the next wait, if it asks for too little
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
	if (deleting->wanted != 0) {
		backend->wanting--;
	}
	*deleting->owner = nil;
	*watch = nil;
	deleting->deleted = true;
	cancel(backend, deleting);
	if (loop->running) {
		loop->sweep = true;
	} else {
		cframeworkBackendSweep(loop);
	}
}

// ~~~~ waiting

static bool ask(cframeworkBackend* backend, ReadyWatchRef watch) {
	ULONG events = afdLocalClose | afdAbort | afdConnectFail;
	if ((watch->wanted & eventloop.ReadyToRead) != 0) {
		events |= afdReceive | afdAccept | afdDisconnect;
	}
	if ((watch->wanted & eventloop.ReadyToWrite) != 0) {
		events |= afdSend;
	}
	watch->poll.Timeout.QuadPart = LLONG_MAX;
	watch->poll.NumberOfHandles = 1;
	watch->poll.Exclusive = FALSE;
	watch->poll.Handles[0].Handle = watch->base;
	watch->poll.Handles[0].Events = events;
	watch->poll.Handles[0].Status = 0;
	memset(&watch->status, 0, sizeof(watch->status));
	watch->status.Status = statusPending;
	NTSTATUS result = NtDeviceIoControlFile(backend->afd, nil, nil, &watch->status, &watch->status, ioctlAfdPoll, &watch->poll, sizeof(watch->poll),
											&watch->poll, sizeof(watch->poll));
	if (result != 0 && result != statusPending) {
		return false;
	}
	watch->pending = true;
	watch->asked = watch->wanted;
	backend->pending++;
	return true;
}

// before each wait: a poll for every watch that wants something and has none out; a poll that asks for too little
// is cancelled, and asked again once the cancellation comes back
static error askAll(cframeworkBackend* backend) {
	for (ReadyWatchRef watch = backend->watches; watch != nil; watch = watch->next) {
		if (watch->deleted) {
			continue;
		}
		if (watch->pending) {
			if ((watch->wanted & ~watch->asked) != 0) {
				cancel(backend, watch);
			}
		} else if (watch->wanted != 0 && !ask(backend, watch)) {
			return errors.System;
		}
	}
	return nil;
}

static Readiness readinessOf(ReadyWatchRef watch) {
	if (watch->status.Status < 0) {
		return eventloop.ReadyToRead | eventloop.ReadyToWrite;	// the poll failed: the socket's next call tells why
	}
	ULONG got = watch->poll.Handles[0].Events;
	Readiness ready = 0;
	if ((got & (afdReceive | afdAccept | afdDisconnect | afdAbort | afdConnectFail)) != 0) {
		ready |= eventloop.ReadyToRead;
	}
	if ((got & (afdSend | afdAbort | afdConnectFail)) != 0) {
		ready |= eventloop.ReadyToWrite;
	}
	return ready;
}

error cframeworkBackendWait(EventLoopRef loop, Duration timeout, bool forever) {
	cframeworkBackend* backend = loop->backend;
	error err = askAll(backend);
	if (err != nil) {
		return err;
	}
	OVERLAPPED_ENTRY entries[completionBatch];
	ULONG count = 0;
	if (!GetQueuedCompletionStatusEx(backend->port, entries, completionBatch, &count, forever ? INFINITE : milliseconds(timeout), FALSE)) {
		return GetLastError() == WAIT_TIMEOUT ? nil : errors.System;
	}
	// every answer is taken in, even when stopping, so no record is thought to be with the OS when it is not
	for (ULONG i = 0; i < count; i++) {
		bool stopping = atomic.LoadBool(&loop->stopping);
		switch (entries[i].lpCompletionKey) {
		case keyWake:
			atomic.StoreBool(&loop->woken, false);
			break;
		case keySignal:
			if (!stopping) {
				cframeworkLoopSignal(loop, (Signal)entries[i].dwNumberOfBytesTransferred);
			}
			break;
		default: {
			ReadyWatchRef watch = answered(backend, &entries[i]);
			if (watch->deleted || stopping || watch->status.Status == statusCancelled) {
				break;
			}
			Readiness ready = readinessOf(watch) & watch->wanted;
			if (ready != 0) {
				cframeworkLoopReady(watch->code, watch->context, ready);
			}
			break;
		}
		}
	}
	return nil;
}

// ~~~~ signals: the console's events

static SRWLOCK signalLock = SRWLOCK_INIT;
static EventLoopRef signalOwner;  // under the lock, as the rest
static bool signalWatched[signalKinds];
static bool handlerInstalled;

static BOOL WINAPI onConsoleEvent(DWORD event) {
	Signal signal;
	switch (event) {
	case CTRL_C_EVENT:
	case CTRL_BREAK_EVENT:
		signal = eventloop.SignalInterrupt;
		break;
	case CTRL_CLOSE_EVENT:
	case CTRL_LOGOFF_EVENT:
	case CTRL_SHUTDOWN_EVENT:
		signal = eventloop.SignalTerminate;
		break;
	default:
		return FALSE;
	}
	AcquireSRWLockShared(&signalLock);
	bool handled = signalOwner != nil && signalWatched[signal];
	if (handled) {
		PostQueuedCompletionStatus(signalOwner->backend->port, (DWORD)signal, keySignal, nil);
	}
	ReleaseSRWLockShared(&signalLock);
	if (handled && signal == eventloop.SignalTerminate) {
		SleepEx(INFINITE, FALSE);  // returning ends the process at once; Windows waits for us up to its own deadline
	}
	return handled ? TRUE : FALSE;	// FALSE: what the event did before, ending the process
}

error cframeworkBackendSignals(EventLoopRef loop, Signal signal, bool watch) {
	cframeworkBackend* backend = loop->backend;
	error err = nil;
	AcquireSRWLockExclusive(&signalLock);
	if (!watch) {
		signalWatched[signal] = false;
		if (--backend->signalsOn == 0) {
			signalOwner = nil;
		}
	} else if (signalOwner != nil && signalOwner != loop) {
		err = errors.AlreadyExists;
	} else if (!handlerInstalled && !SetConsoleCtrlHandler(onConsoleEvent, TRUE)) {
		err = errors.System;
	} else {
		handlerInstalled = true;  // for the life of the process; it does nothing while no signal is watched
		signalOwner = loop;
		signalWatched[signal] = true;
		backend->signalsOn++;
	}
	ReleaseSRWLockExclusive(&signalLock);
	return err;
}

#endif
