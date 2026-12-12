#include <cframework/chrono>
#include <cframework/concurrency/atomic>
#include <cframework/concurrency/channels>
#include <cframework/concurrency/eventloop>
#include <cframework/memory>

#include "loop.h"

#include <stdio.h>	// the Debug report of a slow callback

// The portable part of the loop. Each round waits in the backend (which runs the ready watches' callbacks), then
// takes what the watched channels hold, then runs the timers that are due, then frees what callbacks deleted.
// Timers are a binary heap by deadline; a timer that has run once stays in the heap, after every waiting one, so
// TimerChange never needs memory. Channel and signal watches are short lists. Watches deleted while callbacks run
// are only marked, and freed at the end of the round, so a callback can delete any of them, its own included.

enum {
	channelBatch = 64,	// messages taken from one channel per round, so one busy channel cannot starve the rest
};

static __thread EventLoopRef runningLoop;  // the loop running on this thread

bool cframeworkInsideEventLoop(void) { return runningLoop != nil; }

AllocatorRef cframeworkEventLoopAllocator(EventLoopRef loop) {
	Ensure(loop != nil);
	return loop->allocator;
}

void cframeworkEventLoopSetTasks(EventLoopRef loop, cframeworkLoopTasks const* tasks, pointer state) {
	Ensure(loop != nil && loop->tasks == nil);
	loop->tasks = tasks;
	loop->taskState = state;
}

pointer cframeworkEventLoopTaskState(EventLoopRef loop) {
	Ensure(loop != nil);
	return loop->taskState;
}

// ~~~~ callbacks, timed in Debug

#if defined(cframework_mode_debug)
static Duration const slowCallback = 100 * chrono.Millisecond;

#define callbackStarted() chrono.Now()
static void callbackEnded(Instant started) {
	Duration took = chrono.Since(started);
	if (took > slowCallback) {
		fprintf(stderr, "event loop: a callback ran for %lld ms; callbacks must not wait\n", (long long)(took / chrono.Millisecond));
	}
}
#else
#define callbackStarted() ((Instant){})
#define callbackEnded(started) ((void)(started))
#endif

void cframeworkLoopReady(ReadyCode code, pointer context, Readiness ready) {
	Instant started = callbackStarted();
	code(context, ready);
	callbackEnded(started);
}

static bool stopping(EventLoopRef loop) { return atomic.LoadBool(&loop->stopping); }

static void wake(EventLoopRef loop) {
	if (!atomic.SwapBool(&loop->woken, true)) {
		cframeworkBackendWake(loop);
	}
}

// ~~~~ timers

static bool timerBefore(TimerRef a, TimerRef b) {
	if (a->waiting != b->waiting) {
		return a->waiting;
	}
	if (a->deadline.nanoseconds != b->deadline.nanoseconds) {
		return a->deadline.nanoseconds < b->deadline.nanoseconds;
	}
	return a->order < b->order;
}

static void heapPlace(EventLoopRef loop, usize place, TimerRef timer) {
	loop->timers.Data[place] = timer;
	timer->place = place;
}

static void heapUp(EventLoopRef loop, usize place) {
	TimerRef timer = loop->timers.Data[place];
	while (place > 0) {
		usize parent = (place - 1) / 2;
		if (!timerBefore(timer, loop->timers.Data[parent])) {
			break;
		}
		heapPlace(loop, place, loop->timers.Data[parent]);
		place = parent;
	}
	heapPlace(loop, place, timer);
}

static void heapDown(EventLoopRef loop, usize place) {
	TimerRef timer = loop->timers.Data[place];
	usize count = loop->timers.Length;
	for (;;) {
		usize child = 2 * place + 1;
		if (child >= count) {
			break;
		}
		if (child + 1 < count && timerBefore(loop->timers.Data[child + 1], loop->timers.Data[child])) {
			child++;
		}
		if (!timerBefore(loop->timers.Data[child], timer)) {
			break;
		}
		heapPlace(loop, place, loop->timers.Data[child]);
		place = child;
	}
	heapPlace(loop, place, timer);
}

// after a timer's deadline or waiting changed: up or down to where it belongs
static void heapFix(EventLoopRef loop, usize place) {
	TimerRef timer = loop->timers.Data[place];
	heapUp(loop, place);
	if (timer->place == place) {
		heapDown(loop, place);
	}
}

static void heapRemove(EventLoopRef loop, TimerRef timer) {
	usize place = timer->place;
	usize last = loop->timers.Length - 1;
	TimerRef moved = loop->timers.Data[last];
	loop->timers.Data[last] = nil;
	loop->timers.Length = last;
	if (place != last) {
		heapPlace(loop, place, moved);
		heapFix(loop, place);
	}
}

static void timerSet(TimerRef timer, Duration after, Duration every) {
	Ensure(after >= 0 && every >= 0);
	EventLoopRef loop = timer->loop;
	if (!timer->waiting) {
		loop->timersWaiting++;
	}
	timer->deadline = chrono.Add(chrono.Now(), after);
	timer->every = every;
	timer->order = loop->timerOrder++;
	timer->waiting = true;
}

TimerRef cframework_eventloop_NewTimer(EventLoopRef loop, Duration after, Duration every, TimerCode code, pointer context) {
	Ensure(loop != nil);
	Ensure(code != nil);
	TimerRef timer = cframeworkAllocate(loop->allocator, 1, sizeof(Timer), alignof(Timer), cframeworkAllocationHere);
	if (timer == nil) {
		return nil;
	}
	if (append(&loop->timers, timer) != nil) {
		cframeworkFree(loop->allocator, timer, 1, sizeof(Timer), alignof(Timer), cframeworkAllocationHere);
		return nil;
	}
	timer->loop = loop;
	timer->code = code;
	timer->context = context;
	timer->place = loop->timers.Length - 1;
	timerSet(timer, after, every);
	heapUp(loop, timer->place);
	return timer;
}

void cframework_eventloop_ResetTimer(TimerRef timer, Duration after, Duration every) {
	Ensure(timer != nil);
	timerSet(timer, after, every);
	heapFix(timer->loop, timer->place);
}

static void freeTimer(TimerRef timer) {
	cframeworkFree(timer->loop->allocator, timer, 1, sizeof(Timer), alignof(Timer), cframeworkAllocationHere);
}

void cframework_eventloop_DeleteTimer(TimerRefRef timer) {
	Ensure(timer != nil);
	TimerRef deleting = *timer;
	if (deleting == nil) {
		return;
	}
	EventLoopRef loop = deleting->loop;
	if (deleting->waiting) {
		loop->timersWaiting--;
	}
	heapRemove(loop, deleting);
	freeTimer(deleting);
	*timer = nil;
}

// a timer that runs late runs once: the next deadline counts from now, not from the missed one
static void runTimers(EventLoopRef loop) {
	Instant now = chrono.Now();
	while (loop->timers.Length > 0 && !stopping(loop)) {
		TimerRef timer = loop->timers.Data[0];
		if (!timer->waiting || timer->deadline.nanoseconds > now.nanoseconds) {
			break;
		}
		if (timer->every > 0) {
			Instant next = chrono.Add(timer->deadline, timer->every);
			timer->deadline = next.nanoseconds > now.nanoseconds ? next : chrono.Add(now, timer->every);
			timer->order = loop->timerOrder++;
		} else {
			timer->waiting = false;
			loop->timersWaiting--;
		}
		heapDown(loop, 0);
		Instant started = callbackStarted();
		timer->code(timer->context);  // which may delete the timer, or any other
		callbackEnded(started);
	}
}

// ~~~~ channel watches

static void channelArrived(pointer context) {
	ChannelWatchRef watch = context;
	atomic.StoreBool(&watch->loop->channelsPending, true);
	wake(watch->loop);
}

ChannelWatchRef cframework_eventloop_NewChannelWatch(EventLoopRef loop, ChannelRef channel, ChannelCode code, pointer context) {
	Ensure(loop != nil);
	Ensure(channel != nil);
	Ensure(code != nil);
	ChannelWatchRef watch = cframeworkAllocate(loop->allocator, 1, sizeof(ChannelWatch), alignof(ChannelWatch), cframeworkAllocationHere);
	if (watch == nil) {
		return nil;
	}
	watch->loop = loop;
	watch->channel = channel;
	watch->code = code;
	watch->context = context;
	watch->next = loop->channels;
	loop->channels = watch;
	loop->channelsOpen++;
	cframeworkChannelOnSend(channel, channelArrived, watch);
	atomic.StoreBool(&loop->channelsPending, true);	// it may hold messages already
	return watch;
}

static void freeChannelWatch(ChannelWatchRef watch) {
	cframeworkFree(watch->loop->allocator, watch, 1, sizeof(ChannelWatch), alignof(ChannelWatch), cframeworkAllocationHere);
}

// no longer counted, no longer woken by the channel; unlinked and freed by the caller, or at the end of the round
static void channelWatchEnd(ChannelWatchRef watch) {
	cframeworkChannelOnSend(watch->channel, nil, nil);
	if (!watch->finished) {
		watch->finished = true;
		watch->loop->channelsOpen--;
	}
}

static void unlinkChannelWatch(EventLoopRef loop, ChannelWatchRef watch) {
	for (ChannelWatchRef* link = &loop->channels; *link != nil; link = &(*link)->next) {
		if (*link == watch) {
			*link = watch->next;
			return;
		}
	}
}

void cframework_eventloop_DeleteChannelWatch(ChannelWatchRefRef watch) {
	Ensure(watch != nil);
	ChannelWatchRef deleting = *watch;
	if (deleting == nil) {
		return;
	}
	Ensure(!deleting->deleted);
	channelWatchEnd(deleting);
	EventLoopRef loop = deleting->loop;
	if (loop->running) {
		deleting->deleted = true;
		loop->sweep = true;
	} else {
		unlinkChannelWatch(loop, deleting);
		freeChannelWatch(deleting);
	}
	*watch = nil;
}

static void runChannels(EventLoopRef loop) {
	if (!atomic.SwapBool(&loop->channelsPending, false)) {
		return;
	}
	for (ChannelWatchRef watch = loop->channels; watch != nil && !stopping(loop); watch = watch->next) {
		if (watch->deleted || watch->finished) {
			continue;  // a watch deleted in this round may have outlived its channel already: it is not touched
		}
		usize size = cframeworkChannelMessageSize(watch->channel);
		for (usize taken = 0; !watch->deleted && !watch->finished && !stopping(loop); taken++) {
			if (taken == channelBatch) {
				atomic.StoreBool(&loop->channelsPending, true);	// the rest next round, after everything else has had its turn
				break;
			}
			pointer message = nil;
			error err = cframeworkChannelReceiveTimeout(watch->channel, &message, size, 0);
			if (err == errors.Timeout) {
				break;
			}
			if (err == channels.ErrClosed) {
				watch->finished = true;
				loop->channelsOpen--;
			}
			Instant started = callbackStarted();
			watch->code(watch->context, message);  // nil after the last message: the channel is closed and empty
			callbackEnded(started);
		}
	}
}

// ~~~~ signal watches

SignalWatchRef cframework_eventloop_NewSignalWatch(EventLoopRef loop, Signal signal, SignalCode code, pointer context) {
	Ensure(loop != nil);
	Ensure(signal >= eventloop.SignalTerminate && signal <= eventloop.SignalHangUp);
	Ensure(code != nil);
	if (loop->signalCounts[signal] == 0) {
		error err = cframeworkBackendSignals(loop, signal, true);
		if (err == errors.AlreadyExists) {
			Panic("another event loop watches signals: one loop in the process watches them");
		}
		if (err != nil) {
			return nil;
		}
	}
	SignalWatchRef watch = cframeworkAllocate(loop->allocator, 1, sizeof(SignalWatch), alignof(SignalWatch), cframeworkAllocationHere);
	if (watch == nil) {
		if (loop->signalCounts[signal] == 0) {
			(void)!cframeworkBackendSignals(loop, signal, false);
		}
		return nil;
	}
	watch->loop = loop;
	watch->signal = signal;
	watch->code = code;
	watch->context = context;
	watch->next = loop->signals;
	loop->signals = watch;
	loop->signalCounts[signal]++;
	return watch;
}

static void freeSignalWatch(SignalWatchRef watch) {
	cframeworkFree(watch->loop->allocator, watch, 1, sizeof(SignalWatch), alignof(SignalWatch), cframeworkAllocationHere);
}

static void unlinkSignalWatch(EventLoopRef loop, SignalWatchRef watch) {
	for (SignalWatchRef* link = &loop->signals; *link != nil; link = &(*link)->next) {
		if (*link == watch) {
			*link = watch->next;
			return;
		}
	}
}

void cframework_eventloop_DeleteSignalWatch(SignalWatchRefRef watch) {
	Ensure(watch != nil);
	SignalWatchRef deleting = *watch;
	if (deleting == nil) {
		return;
	}
	Ensure(!deleting->deleted);
	EventLoopRef loop = deleting->loop;
	if (--loop->signalCounts[deleting->signal] == 0) {
		(void)!cframeworkBackendSignals(loop, deleting->signal, false);
	}
	if (loop->running) {
		deleting->deleted = true;
		loop->sweep = true;
	} else {
		unlinkSignalWatch(loop, deleting);
		freeSignalWatch(deleting);
	}
	*watch = nil;
}

void cframeworkLoopSignal(EventLoopRef loop, Signal signal) {
	for (SignalWatchRef watch = loop->signals; watch != nil && !stopping(loop); watch = watch->next) {
		if (!watch->deleted && watch->signal == signal) {
			Instant started = callbackStarted();
			watch->code(watch->context, signal);
			callbackEnded(started);
		}
	}
}

// ~~~~ the loop

static void sweep(EventLoopRef loop) {
	if (!loop->sweep) {
		return;
	}
	loop->sweep = false;
	for (ChannelWatchRef* link = &loop->channels; *link != nil;) {
		ChannelWatchRef watch = *link;
		if (watch->deleted) {
			*link = watch->next;
			freeChannelWatch(watch);
		} else {
			link = &watch->next;
		}
	}
	for (SignalWatchRef* link = &loop->signals; *link != nil;) {
		SignalWatchRef watch = *link;
		if (watch->deleted) {
			*link = watch->next;
			freeSignalWatch(watch);
		} else {
			link = &watch->next;
		}
	}
	cframeworkBackendSweep(loop);
}

// something to wait for: a timer, a ready watch that wants something, an open channel, a signal
static bool alive(EventLoopRef loop) {
	return loop->timersWaiting > 0 || cframeworkBackendWanting(loop) || loop->channelsOpen > 0 || loop->signals != nil ||
		   (loop->tasks != nil && loop->tasks->alive(loop->taskState));
}

void cframeworkEventLoopWake(EventLoopRef loop) {
	Ensure(loop != nil);
	wake(loop);
}

// closes what the loop holds of the OS and of other objects; the memory stays for its owner to free
// `unwind`: eventloop.Delete lets the loop's tasks end through their own error paths; an arena's cleanup cannot, since
// what they hold from the arena has been closed already (cleanups run newest first), so it frees them as they are
static void loopClose(EventLoopRef loop, bool unwind) {
	if (loop->tasks != nil) {
		loop->tasks->end(loop->taskState, unwind);	// first, while every watch and timer a task holds still works
		loop->tasks = nil;
	}
	for (ChannelWatchRef watch = loop->channels; watch != nil; watch = watch->next) {
		if (!watch->deleted) {
			channelWatchEnd(watch);
		}
	}
	for (Signal signal = eventloop.SignalTerminate; signal <= eventloop.SignalHangUp; signal++) {
		if (loop->signalCounts[signal] > 0) {
			loop->signalCounts[signal] = 0;
			(void)!cframeworkBackendSignals(loop, signal, false);
		}
	}
	cframeworkBackendDelete(loop);
}

static void loopCleanup(pointer object) { loopClose(object, false); }

EventLoopRef cframework_eventloop_New(AllocatorRef allocator) {
	Ensure(allocator != nil);
	EventLoopRef loop = cframeworkAllocate(allocator, 1, sizeof(EventLoop), alignof(EventLoop), cframeworkAllocationHere);
	if (loop == nil) {
		return nil;
	}
	loop->allocator = allocator;
	loop->timers = TimerRefListNew(allocator, (ListOptions){.Capacity = 8});
	bool made = loop->timers.Capacity > 0 && cframeworkBackendNew(loop) == nil;
	if (made && memory.AddCleanup(allocator, loopCleanup, loop, &loop->cleanup) != nil) {
		cframeworkBackendDelete(loop);
		made = false;
	}
	if (!made) {
		TimerRefListDelete(&loop->timers);
		cframeworkFree(allocator, loop, 1, sizeof(EventLoop), alignof(EventLoop), cframeworkAllocationHere);
		return nil;
	}
	return loop;
}

void cframework_eventloop_Delete(EventLoopRefRef loop) {
	Ensure(loop != nil);
	EventLoopRef deleting = *loop;
	if (deleting == nil) {
		return;
	}
	if (deleting->running) {
		Panic("deleting an event loop while it runs");
	}
	loopClose(deleting, true);
	memory.RemoveCleanup(deleting->allocator, deleting->cleanup);
	for (usize i = 0; i < deleting->timers.Length; i++) {
		freeTimer(deleting->timers.Data[i]);
	}
	TimerRefListDelete(&deleting->timers);
	while (deleting->channels != nil) {
		ChannelWatchRef watch = deleting->channels;
		deleting->channels = watch->next;
		freeChannelWatch(watch);
	}
	while (deleting->signals != nil) {
		SignalWatchRef watch = deleting->signals;
		deleting->signals = watch->next;
		freeSignalWatch(watch);
	}
	cframeworkFree(deleting->allocator, deleting, 1, sizeof(EventLoop), alignof(EventLoop), cframeworkAllocationHere);
	*loop = nil;
}

void cframework_eventloop_Stop(EventLoopRef loop) {
	Ensure(loop != nil);
	atomic.StoreBool(&loop->stopping, true);
	wake(loop);
}

error cframework_eventloop_Run(EventLoopRef loop) {
	Ensure(loop != nil);
	if (runningLoop != nil) {
		Panic("an event loop already runs on this thread");
	}
	runningLoop = loop;
	loop->running = true;
	error err = nil;
	while (!stopping(loop) && alive(loop)) {
		if (loop->tasks != nil) {
			loop->tasks->run(loop->taskState);	// tasks started, woken or timed out since the last round
			sweep(loop);
			if (stopping(loop) || !alive(loop)) {
				break;
			}
		}
		bool forever = true;
		Duration timeout = 0;
		if (atomic.LoadBool(&loop->channelsPending) || (loop->tasks != nil && loop->tasks->canRun(loop->taskState))) {
			forever = false;
		} else if (loop->timersWaiting > 0) {
			forever = false;
			timeout = chrono.Until(loop->timers.Data[0]->deadline);
			timeout = timeout > 0 ? timeout : 0;
		}
		err = cframeworkBackendWait(loop, timeout, forever);
		if (err != nil) {
			break;
		}
		runChannels(loop);
		runTimers(loop);
		sweep(loop);
	}
	loop->running = false;
	runningLoop = nil;
	sweep(loop);
	atomic.StoreBool(&loop->stopping, false);
	return err;
}
