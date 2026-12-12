#include "resolve.h"

#include <cframework/concurrency/atomic>
#include <cframework/concurrency/channels>
#include <cframework/concurrency/locks>
#include <cframework/concurrency/threads>

// A lookup an event loop starts waits in a queue for one of two threads, started at the first lookup and never
// stopped. The thread asks the C library, then sends the lookup back on its own channel, which the loop watches.
// The lookup's memory is the system allocator's, so the thread can free it: a lookup deleted before its answer is
// left to the thread, which frees it once the C library returns. Who has it is one atomic state:
//
//	running		the thread may still be asking; deleting it now moves it to `abandoned`, and the thread frees it
//	answered	the thread has sent it, or is about to; deleting it waits for the message, then frees it
//	abandoned	nobody on the loop has it any more

cframeworkDefinePackageError(dns, ErrNoSuchHost, "no such host");
cframeworkDefinePackageError(dns, ErrNoAnswer, "the name servers did not answer");

enum { workerCount = 2 };

enum : uint32 { lookupRunning, lookupAnswered, lookupAbandoned };

struct NameLookup {
	EventLoopRef loop;
	LookupCode code;
	pointer context;
	ChannelRef answers;		// capacity 1, so the thread never waits to send
	ChannelWatchRef watch;	// nil once the answer has been handed to the code
	pointer cleanup;		// with the loop's allocator, when it frees in bulk
	AtomicUint32 state;
	bool queued;			// still waiting for a thread: guarded by the queue's mutex
	NameLookupRef next;		// in the queue
	char name[cframeworkDnsNameSize];
	usize nameLength;
	bool notAName;	 // longer than any name: answered without asking
	error err;
	AddressList addresses;	// the system allocator's
};
DefineChannel(NameLookup);

static struct {
	MutexRef mutex;
	ConditionRef filled;
	NameLookupRef first;
	NameLookupRef last;
} queue;

static Once workersStarted;

// ~~~~ what both kinds of lookup share

bool cframeworkDnsName(string name, char terminated[cframeworkDnsNameSize]) {
	if (name.Length == 0 || name.Length >= cframeworkDnsNameSize - 1 || memchr(name.Data, 0, name.Length) != nil) {
		return false;
	}
	memcpy(terminated, name.Data, name.Length);
	terminated[name.Length] = 0;
	return true;
}

error cframeworkDnsAdd(AddressListRef addresses, Address address) {
	for (usize i = 0; i < addresses->Length; i++) {
		if (net.AddressEqual(at(*addresses, i), address)) {
			return nil;
		}
	}
	return append(addresses, address);
}

// a task looks up as event-loop code does, then waits for the answer on its loop; the answer is copied into a list from
// the allocator before the lookup goes
typedef struct {
	pointer task;
	bool answered;
	error err;
	AddressArrayMC addresses;
} TaskLookup;

static void onTaskAnswer(pointer context, error err, AddressArrayMC addresses) {
	TaskLookup* asked = context;
	asked->answered = true;
	asked->err = err;
	asked->addresses = addresses;
	cframeworkTaskHooksInstalled()->wake(asked->task);
}

static error lookupInTask(pointer task, AllocatorRef allocator, string name, AddressListRef addresses) {
	cframeworkTaskHooks const* hooks = cframeworkTaskHooksInstalled();
	TaskLookup asked = {.task = task};
	NameLookupRef lookup = cframework_dns_StartLookup(hooks->loop(task), name, onTaskAnswer, &asked);
	if (lookup == nil) {
		return errors.OutOfMemory;
	}
	error err = nil;
	while (!asked.answered && err == nil) {
		err = hooks->park(0, true);	 // nil, or errors.Cancelled
	}
	if (asked.answered) {
		err = asked.err;
		usize count = asked.addresses.Length;
		if (err == nil) {
			*addresses = AddressListNew(allocator, (ListOptions){.Capacity = count, .Limit = count});
			err = addresses->Data != nil ? AddressListAppendMany(addresses, asked.addresses) : errors.OutOfMemory;
		}
		if (err != nil) {
			AddressListDelete(addresses);
		}
	}
	cframework_dns_DeleteLookup(&lookup);	// drops it, when the task was cancelled before the answer
	return err;
}

error cframework_dns_Lookup(AllocatorRef allocator, string name, AddressListRef addresses) {
	Ensure(allocator != nil && addresses != nil);
	*addresses = (AddressList){};
	pointer task = cframeworkCurrentTask();
	if (task != nil) {
		return lookupInTask(task, allocator, name, addresses);
	}
	if (cframeworkInsideEventLoop()) {
		Panic("dns.Lookup waits for the answer: event-loop code uses dns.StartLookup, a task waits as it is");
	}
	return cframeworkDnsResolve(allocator, name, addresses);
}

// ~~~~ the threads

static void lookupFree(NameLookupRef lookup) {
	AddressListDelete(&lookup->addresses);
	channels.Delete(&lookup->answers);
	DeleteValue(memory.System(), &lookup);
}

static error dnsWorker(pointer context) {
	(void)context;
	for (;;) {
		locks.Lock(queue.mutex);
		while (queue.first == nil) {
			locks.Wait(queue.filled, queue.mutex);
		}
		NameLookupRef lookup = queue.first;
		queue.first = lookup->next;
		queue.last = queue.first != nil ? queue.last : nil;
		lookup->queued = false;
		locks.Unlock(queue.mutex);

		string name = {lookup->name, lookup->nameLength};
		lookup->err = lookup->notAName ? dns.ErrNoSuchHost : cframeworkDnsResolve(memory.System(), name, &lookup->addresses);
		if (atomic.CompareAndSwapUint32(&lookup->state, lookupRunning, lookupAnswered)) {
			NameLookupRef answer = lookup;
			NameLookupChannelSend(lookup->answers, &answer);
		} else {
			lookupFree(lookup);	 // deleted while the C library worked
		}
	}
	return nil;
}

static error startWorkers(void) {
	queue.mutex = locks.NewMutex(memory.System());
	queue.filled = locks.NewCondition(memory.System());
	if (queue.mutex == nil || queue.filled == nil) {
		return errors.OutOfMemory;
	}
	for (usize i = 0; i < workerCount; i++) {
		// never waited for: they wait for lookups for as long as the process lives
		if (threads.New(memory.System(), dnsWorker, nil, (ThreadOptions){.Name = NewStringOf("dns")}) == nil) {
			return errors.OutOfMemory;
		}
	}
	return nil;
}

// ~~~~ lookups for event loops

// on the loop's thread: the watch hands the answer to the code, then goes, so the loop does not wait for more
static void onAnswer(pointer context, pointer message) {
	NameLookupRef lookup = context;
	if (message == nil) {
		return;	 // the channel closed, which only deleting does
	}
	eventloop.DeleteChannelWatch(&lookup->watch);
	lookup->code(lookup->context, lookup->err, AddressListView(&lookup->addresses));	 // may delete the lookup
}

static void lookupCleanup(pointer object) {
	NameLookupRef lookup = object;
	lookup->cleanup = nil;	// the allocator is running its cleanups: nothing to remove
	cframework_dns_DeleteLookup(&lookup);
}

NameLookupRef cframework_dns_StartLookup(EventLoopRef loop, string name, LookupCode code, pointer context) {
	Ensure(loop != nil && code != nil);
	if (locks.RunOnce(&workersStarted, startWorkers) != nil) {
		return nil;
	}
	NameLookupRef lookup = NewValue(memory.System(), NameLookup);
	if (lookup == nil) {
		return nil;
	}
	lookup->loop = loop;
	lookup->code = code;
	lookup->context = context;
	lookup->notAName = name.Length >= sizeof(lookup->name);
	lookup->nameLength = lookup->notAName ? 0 : name.Length;
	if (lookup->nameLength > 0) {
		memcpy(lookup->name, name.Data, lookup->nameLength);
	}
	lookup->answers = NameLookupChannelNew(memory.System(), 1);
	lookup->watch = lookup->answers != nil ? eventloop.NewChannelWatch(loop, lookup->answers, onAnswer, lookup) : nil;
	error err = lookup->watch != nil ? nil : errors.OutOfMemory;
	err = err != nil ? err : memory.AddCleanup(cframeworkEventLoopAllocator(loop), lookupCleanup, lookup, &lookup->cleanup);
	if (err != nil) {
		eventloop.DeleteChannelWatch(&lookup->watch);
		if (lookup->answers != nil) {
			channels.Delete(&lookup->answers);
		}
		DeleteValue(memory.System(), &lookup);
		return nil;
	}
	locks.Lock(queue.mutex);
	lookup->queued = true;
	if (queue.last != nil) {
		queue.last->next = lookup;
	} else {
		queue.first = lookup;
	}
	queue.last = lookup;
	locks.Signal(queue.filled);
	locks.Unlock(queue.mutex);
	return lookup;
}

// takes the lookup out of the queue if no thread has it yet
static bool unqueue(NameLookupRef lookup) {
	locks.Lock(queue.mutex);
	bool waiting = lookup->queued;
	if (waiting) {
		NameLookupRef before = nil;
		for (NameLookupRef at = queue.first; at != lookup; at = at->next) {
			before = at;
		}
		if (before != nil) {
			before->next = lookup->next;
		} else {
			queue.first = lookup->next;
		}
		if (queue.last == lookup) {
			queue.last = before;
		}
	}
	locks.Unlock(queue.mutex);
	return waiting;
}

void cframework_dns_DeleteLookup(NameLookupRefRef reference) {
	Ensure(reference != nil);
	NameLookupRef lookup = *reference;
	if (lookup == nil) {
		return;
	}
	*reference = nil;
	if (lookup->cleanup != nil) {
		memory.RemoveCleanup(cframeworkEventLoopAllocator(lookup->loop), lookup->cleanup);
		lookup->cleanup = nil;
	}
	bool answered = lookup->watch == nil;  // the code has had the answer
	eventloop.DeleteChannelWatch(&lookup->watch);
	if (!answered) {
		if (unqueue(lookup)) {
			lookupFree(lookup);	 // no thread ever saw it
			return;
		}
		if (atomic.CompareAndSwapUint32(&lookup->state, lookupRunning, lookupAbandoned)) {
			return;	 // the thread frees it when the C library returns
		}
		// answered, the message on its way or already in the channel: take it, so the channel is empty
		NameLookupRef answer = nil;
		(void)!NameLookupChannelReceive(lookup->answers, &answer);
	}
	lookupFree(lookup);
}
