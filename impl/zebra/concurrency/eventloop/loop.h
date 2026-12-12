#ifndef cframework_impl_zebra_concurrency_eventloop_loop_h
#define cframework_impl_zebra_concurrency_eventloop_loop_h

// What the event loop's files share. eventloop.c has the portable part: running, timers, channel and signal
// watches. Each platform's file (eventloop_unix.c, eventloop_windows.c) has the backend: how the loop waits, its
// ready watches, waking it from other threads, and how signals reach it.

#include <cframework/concurrency/atomic>
#include <cframework/concurrency/eventloop>

DefineArray(TimerRef);

typedef struct cframeworkBackend cframeworkBackend;  // the platform's

struct Timer {
	EventLoopRef loop;
	TimerCode code;
	pointer context;
	Instant deadline;
	Duration every;
	uint64 order;  // ties between equal deadlines go to the older
	usize place;   // in the heap
	bool waiting;  // false: it has run and waits for TimerChange; it stays in the heap, last, so the heap never grows
};

struct ChannelWatch {
	EventLoopRef loop;
	ChannelRef channel;
	ChannelCode code;
	pointer context;
	bool finished;	// the channel is closed and empty, and the code has been told
	bool deleted;	// deleted while callbacks ran: freed once they have
	ChannelWatchRef next;
};

struct SignalWatch {
	EventLoopRef loop;
	Signal signal;
	SignalCode code;
	pointer context;
	bool deleted;
	SignalWatchRef next;
};

enum { signalKinds = 3 };

struct EventLoop {
	AllocatorRef allocator;
	pointer cleanup;
	cframeworkBackend* backend;
	AtomicBool stopping;
	AtomicBool woken;			 // a wake-up is on its way: nobody else needs to send one
	AtomicBool channelsPending;	 // a watched channel may have something
	bool running;
	bool sweep;				// something was deleted while callbacks ran
	TimerRefList timers;	// a heap by deadline, waiting timers first
	usize timersWaiting;
	uint64 timerOrder;
	ChannelWatchRef channels;
	usize channelsOpen;	 // watches whose channel has not finished
	SignalWatchRef signals;
	usize signalCounts[signalKinds];
	cframeworkLoopTasks const* tasks;	// the task block's, once a task has started on this loop
	pointer taskState;
};

// ~~~~ the backend's, one per platform

error cframeworkBackendNew(EventLoopRef loop);
void cframeworkBackendDelete(EventLoopRef loop);  // with its ready watches, whose owners are told

// waits until something is ready, the loop is woken, or `timeout` passes (`forever`: no limit), and runs the ready
// watches' callbacks; a wake-up clears `woken`, a signal goes to cframeworkLoopSignal
[[nodiscard]] error cframeworkBackendWait(EventLoopRef loop, Duration timeout, bool forever);

bool cframeworkBackendWanting(EventLoopRef loop);	// some ready watch wants something
void cframeworkBackendSweep(EventLoopRef loop);		// frees the ready watches deleted while callbacks ran
void cframeworkBackendWake(EventLoopRef loop);		// from any thread

// starts or stops the OS sending this signal to the loop: errors.AlreadyExists when another loop has the process's
// signals, errors.System when the OS has no room for what it needs; stopping cannot fail
[[nodiscard]] error cframeworkBackendSignals(EventLoopRef loop, Signal signal, bool watch);

// ~~~~ the portable part's, for the backends

void cframeworkLoopSignal(EventLoopRef loop, Signal signal);
void cframeworkLoopReady(ReadyCode code, pointer context, Readiness ready);  // runs a ready watch's callback

#endif
