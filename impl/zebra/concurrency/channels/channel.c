#include <cframework/chrono>
#include <cframework/concurrency/channels>
#include <cframework/concurrency/locks>

cframeworkDefinePackageError(channels, ErrClosed, "channel closed");

// A mutex, two conditions and a ring of references after the channel itself, in one allocation. Portable: it is
// built only on the sync block. A message is copied in and out with memcpy, through the address of the caller's
// reference variable; every object pointer has the same size and form on the platforms cframework runs on.
//
// Hand-over (capacity 0) uses a ring of one: the sender puts its message in, then waits until a receiver has taken
// it, counted by `taken`. A sender whose time runs out first takes its message back. A sender that only tries
// succeeds when a receiver is already waiting, as in Go: that receiver takes the message as soon as it runs.
//
// A task waits apart from threads: it is put on the channel's list for what it waits for, the channel is unlocked,
// and only the task waits (park). Whatever signals the threads' condition wakes the tasks on its list too.

typedef struct ChannelTaskWaiter ChannelTaskWaiter;
struct ChannelTaskWaiter {
	pointer task;
	ChannelRef channel;
	ChannelTaskWaiter** list;
	ChannelTaskWaiter* next;
};

struct Channel {
	MutexRef mutex;
	ConditionRef filled;   // a message arrived, or the channel closed
	ConditionRef emptied;  // a message was taken, or the channel closed
	AllocatorRef allocator;
	usize messageSize;	   // of the type the references point to: checked on every send and receive
	bool handOver;
	bool closed;
	usize slots;	  // the ring's length
	usize first;	  // the oldest message
	usize count;	  // messages in the ring
	uint64 sent;	  // messages ever put in the ring
	uint64 taken;	  // messages ever taken out
	usize waiting;	  // threads inside a wait, which channels.Delete checks for
	usize receiving;  // receivers inside a wait, which a hand-over that only tries looks for
	ChannelTaskWaiter* tasksFilled;	  // tasks waiting for a message, or the channel's closing
	ChannelTaskWaiter* tasksEmptied;  // tasks waiting for a take, or room
	void (*wake)(pointer context);	// an event loop's channel watch
	pointer wakeContext;
	pointer ring[];
};

static pointer const channelNothing = nil;

static usize channelSize(usize slots) { return sizeof(Channel) + slots * sizeof(pointer); }

static void channelCheck(ChannelRef channel, usize messageSize) {
	Ensure(channel != nil);
	if (cframeworkChecks && messageSize != channel->messageSize) {
		Panic("a message of another type than the channel carries");
	}
}

static void channelUnlist(ChannelTaskWaiter* waiter) {
	for (ChannelTaskWaiter** link = waiter->list; *link != nil; link = &(*link)->next) {
		if (*link == waiter) {
			*link = waiter->next;
			return;
		}
	}
}

// for a task freed while it waits here, its loop closed by an arena
static void channelLeave(pointer argument) {
	ChannelTaskWaiter* waiter = argument;
	locks.Lock(waiter->channel->mutex);
	channelUnlist(waiter);
	waiter->channel->waiting--;
	locks.Unlock(waiter->channel->mutex);
}

// a condition was signalled: every task waiting for it looks again
static void channelWakeTasks(ChannelTaskWaiter* waiters) {
	for (ChannelTaskWaiter* waiter = waiters; waiter != nil; waiter = waiter->next) {
		cframeworkTaskHooksInstalled()->wake(waiter->task);
	}
}

// waits on a condition until woken or `deadline`; `forever` ignores the deadline. The caller checks the state again.
// nil, or errors.Cancelled for a task that was cancelled.
static error channelWait(ChannelRef channel, ConditionRef condition, bool forever, Instant deadline) {
	channel->waiting++;
	error err = nil;
	pointer task = cframeworkCurrentTask();
	if (task != nil) {
		cframeworkTaskHooks const* hooks = cframeworkTaskHooksInstalled();
		ChannelTaskWaiter waiter = {task, channel, condition == channel->filled ? &channel->tasksFilled : &channel->tasksEmptied, nil};
		waiter.next = *waiter.list;
		*waiter.list = &waiter;
		hooks->leaving(channelLeave, &waiter);
		locks.Unlock(channel->mutex);
		err = hooks->park(forever ? 0 : chrono.Until(deadline), forever);
		locks.Lock(channel->mutex);
		hooks->leaving(nil, nil);
		channelUnlist(&waiter);
		err = err == errors.Cancelled ? err : nil;	// a timeout shows on the next check
	} else if (forever) {
		locks.Wait(condition, channel->mutex);
	} else {
		(void)!locks.WaitTimeout(condition, channel->mutex, chrono.Until(deadline));	 // a timeout shows on the next check
	}
	channel->waiting--;
	return err;
}

// true when a wait with this timeout has no time left
static bool channelTimeIsUp(bool forever, Duration timeout, Instant deadline) {
	return !forever && (timeout <= 0 || chrono.Until(deadline) <= 0);
}

ChannelRef cframeworkNewChannel(AllocatorRef allocator, usize messageSize, usize capacity, AllocationSiteRefMC site) {
	Ensure(allocator != nil);
	usize slots = capacity == 0 ? 1 : capacity;
	if (slots > (usizeMax - sizeof(Channel)) / sizeof(pointer)) {
		return nil;
	}
	ChannelRef channel = cframeworkAllocate(allocator, 1, channelSize(slots), alignof(Channel), site);
	if (channel == nil) {
		return nil;
	}
	channel->mutex = locks.NewMutex(allocator);
	channel->filled = locks.NewCondition(allocator);
	channel->emptied = locks.NewCondition(allocator);
	if (channel->mutex == nil || channel->filled == nil || channel->emptied == nil) {
		locks.DeleteCondition(&channel->emptied);
		locks.DeleteCondition(&channel->filled);
		locks.DeleteMutex(&channel->mutex);
		cframeworkFree(allocator, channel, 1, channelSize(slots), alignof(Channel), site);
		return nil;
	}
	channel->allocator = allocator;
	channel->messageSize = messageSize;
	channel->handOver = capacity == 0;
	channel->slots = slots;
	return channel;
}

// ~~~~ sending

static error channelSend(ChannelRef channel, pointer message, usize messageSize, bool forever, Duration timeout) {
	channelCheck(channel, messageSize);
	Ensure(message != nil);
	Instant deadline = {};
	if (!forever && timeout > 0) {
		deadline = chrono.Add(chrono.Now(), timeout);
	}
	locks.Lock(channel->mutex);
	for (;;) {
		if (channel->closed) {
			locks.Unlock(channel->mutex);
			Panic("sending on a closed channel");
		}
		bool room = channel->count < channel->slots;
		if (room && channel->handOver && !forever && timeout <= 0 && channel->receiving == 0) {
			room = false;  // trying a hand-over with no receiver waiting
		}
		if (room) {
			break;
		}
		if (channelTimeIsUp(forever, timeout, deadline)) {
			locks.Unlock(channel->mutex);
			return errors.Timeout;
		}
		if (channelWait(channel, channel->emptied, forever, deadline) != nil) {
			locks.Unlock(channel->mutex);
			return errors.Cancelled;  // the message stays the sender's
		}
	}

	memcpy(&channel->ring[(channel->first + channel->count) % channel->slots], message, sizeof(pointer));
	channel->count++;
	channel->sent++;
	locks.Signal(channel->filled);
	channelWakeTasks(channel->tasksFilled);
	if (channel->wake != nil) {
		channel->wake(channel->wakeContext);
	}
	if (!channel->handOver) {
		memcpy(message, &channelNothing, sizeof(pointer));
		locks.Unlock(channel->mutex);
		return nil;
	}

	// a waiting receiver is bound to take it: only a send with a real timeout, or a cancelled task's, can give up
	uint64 ticket = channel->sent;
	bool canGiveUp = !forever && timeout > 0;
	error giveUp = errors.Timeout;
	for (;;) {
		if (channel->taken >= ticket) {
			memcpy(message, &channelNothing, sizeof(pointer));
			locks.Unlock(channel->mutex);
			return nil;
		}
		if (channel->closed) {
			locks.Unlock(channel->mutex);
			Panic("sending on a closed channel");
		}
		if ((canGiveUp && channelTimeIsUp(false, timeout, deadline)) || giveUp == errors.Cancelled) {
			channel->ring[channel->first] = nil;  // still the only message: nobody else could put one in
			channel->count--;
			channel->sent--;
			locks.Broadcast(channel->emptied);  // room again, for senders waiting for it
			channelWakeTasks(channel->tasksEmptied);
			locks.Unlock(channel->mutex);
			return giveUp;
		}
		if (channelWait(channel, channel->emptied, !canGiveUp, deadline) != nil) {
			giveUp = errors.Cancelled;	// taken back on the next turn, unless a receiver took it meanwhile
		}
	}
}

void cframeworkChannelSend(ChannelRef channel, pointer message, usize messageSize) {
	(void)!channelSend(channel, message, messageSize, true, 0);	 // waiting forever cannot time out
}

error cframeworkChannelSendTimeout(ChannelRef channel, pointer message, usize messageSize, Duration timeout) {
	return channelSend(channel, message, messageSize, false, timeout);
}

// ~~~~ receiving

static error channelReceive(ChannelRef channel, pointer message, usize messageSize, bool forever, Duration timeout) {
	channelCheck(channel, messageSize);
	Ensure(message != nil);
	Instant deadline = {};
	if (!forever && timeout > 0) {
		deadline = chrono.Add(chrono.Now(), timeout);
	}
	locks.Lock(channel->mutex);
	for (;;) {
		if (channel->count > 0) {
			memcpy(message, &channel->ring[channel->first], sizeof(pointer));
			channel->ring[channel->first] = nil;
			channel->first = (channel->first + 1) % channel->slots;
			channel->count--;
			channel->taken++;
			if (channel->handOver) {
				locks.Broadcast(channel->emptied);  // the sender waiting for this take, and any waiting for room
			} else {
				locks.Signal(channel->emptied);
			}
			channelWakeTasks(channel->tasksEmptied);
			locks.Unlock(channel->mutex);
			return nil;
		}
		error err = nil;
		if (channel->closed) {
			err = channels.ErrClosed;
		} else if (channelTimeIsUp(forever, timeout, deadline)) {
			err = errors.Timeout;
		}
		if (err != nil) {
			locks.Unlock(channel->mutex);
			memcpy(message, &channelNothing, sizeof(pointer));
			return err;
		}
		channel->receiving++;
		error cancelled = channelWait(channel, channel->filled, forever, deadline);
		channel->receiving--;
		if (cancelled != nil) {
			locks.Unlock(channel->mutex);
			memcpy(message, &channelNothing, sizeof(pointer));
			return cancelled;
		}
	}
}

error cframeworkChannelReceive(ChannelRef channel, pointer message, usize messageSize) {
	return channelReceive(channel, message, messageSize, true, 0);
}

error cframeworkChannelReceiveTimeout(ChannelRef channel, pointer message, usize messageSize, Duration timeout) {
	return channelReceive(channel, message, messageSize, false, timeout);
}

// ~~~~

usize cframeworkChannelMessageSize(ChannelRef channel) {
	Ensure(channel != nil);
	return channel->messageSize;
}

void cframework_channels_Close(ChannelRef channel) {
	Ensure(channel != nil);
	locks.Lock(channel->mutex);
	if (channel->closed) {
		locks.Unlock(channel->mutex);
		Panic("closing a closed channel");
	}
	channel->closed = true;
	locks.Broadcast(channel->filled);
	locks.Broadcast(channel->emptied);
	channelWakeTasks(channel->tasksFilled);
	channelWakeTasks(channel->tasksEmptied);
	if (channel->wake != nil) {
		channel->wake(channel->wakeContext);
	}
	locks.Unlock(channel->mutex);
}

void cframeworkChannelOnSend(ChannelRef channel, void (*wake)(pointer context), pointer context) {
	Ensure(channel != nil);
	locks.Lock(channel->mutex);
	Ensure(wake == nil || channel->wake == nil);  // one watch per channel
	channel->wake = wake;
	channel->wakeContext = context;
	locks.Unlock(channel->mutex);
}

void cframework_channels_Delete(ChannelRefRef channel) {
	Ensure(channel != nil);
	ChannelRef deleting = *channel;
	if (deleting == nil) {
		return;
	}
	if (cframeworkChecks) {
		locks.Lock(deleting->mutex);
		usize count = deleting->count;
		usize waiting = deleting->waiting;
		bool watched = deleting->wake != nil;
		locks.Unlock(deleting->mutex);
		if (count != 0) {
			Panic("deleting a channel that still holds messages");
		}
		if (waiting != 0) {
			Panic("deleting a channel a thread is waiting on");
		}
		if (watched) {
			Panic("deleting a channel an event loop watches: delete the watch first");
		}
	}
	locks.DeleteCondition(&deleting->emptied);
	locks.DeleteCondition(&deleting->filled);
	locks.DeleteMutex(&deleting->mutex);
	cframeworkFree(deleting->allocator, deleting, 1, channelSize(deleting->slots), alignof(Channel), cframeworkAllocationHere);
	*channel = nil;
}
