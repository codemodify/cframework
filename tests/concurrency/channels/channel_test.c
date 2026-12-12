#include <cframework/testing>

#include <cframework/chrono>
#include <cframework/concurrency/atomic>
#include <cframework/concurrency/channels>
#include <cframework/concurrency/threads>
#include <cframework/memory>

typedef struct {
	int32 Id;
	uint64 Answer;
	AtomicInt32 received;  // how many times a receiver got it
} Lookup;
DefineRef(Lookup);
DefineChannel(Lookup);
DefineChannel(uint64);  // for the wrong-type tests

enum { senders = 4, receivers = 4, perSender = 2000 };

// what the threads of one test share
typedef struct {
	ChannelRef channel;
	Lookup lookups[senders * perSender];
	AtomicInt32 nextSender;
	Duration nap;		  // how long a receiver waits before it receives
	LookupRef received;	  // what a single receiver got
	error result;		  // what it was told
} Exchange;
DefineRef(Exchange);

static error SendShare(pointer context) {
	ExchangeRef exchange = context;
	int32 sender = atomic.AddInt32(&exchange->nextSender, 1) - 1;
	for (int32 i = 0; i < perSender; i++) {
		LookupRef lookup = &exchange->lookups[sender * perSender + i];
		LookupChannelSend(exchange->channel, &lookup);
		if (lookup != nil) {
			return errors.Timeout;	// a sent reference must be nil afterwards
		}
	}
	return nil;
}

static error ReceiveUntilClosed(pointer context) {
	ExchangeRef exchange = context;
	LookupRef lookup;
	while (LookupChannelReceive(exchange->channel, &lookup) == nil) {
		atomic.AddInt32(&lookup->received, 1);
	}
	return lookup == nil ? nil : errors.Timeout;  // the reference is nil once the channel is closed and empty
}

static error ReceiveOnce(pointer context) {
	ExchangeRef exchange = context;
	chrono.Sleep(exchange->nap);
	exchange->result = LookupChannelReceive(exchange->channel, &exchange->received);
	return nil;
}

static ThreadRef Start(ThreadCode code, pointer context) {
	ThreadRef thread = threads.New(memory.System(), code, context, (ThreadOptions){});
	Check(thread != nil);
	return thread;
}

static void Finish(ThreadRef thread) {
	Check(threads.Wait(thread) == nil);
	threads.Delete(&thread);
}

// every message reaches exactly one receiver, whatever the capacity
static void SendAndReceiveFromMany(usize capacity) {
	static Exchange exchange;
	memset(&exchange, 0, sizeof(exchange));
	for (int32 i = 0; i < senders * perSender; i++) {
		exchange.lookups[i].Id = i;
	}
	exchange.channel = LookupChannelNew(memory.System(), capacity);
	Check(exchange.channel != nil);
	ThreadRef receiving[receivers];
	ThreadRef sending[senders];
	for (int32 i = 0; i < receivers; i++) {
		receiving[i] = Start(ReceiveUntilClosed, &exchange);
	}
	for (int32 i = 0; i < senders; i++) {
		sending[i] = Start(SendShare, &exchange);
	}
	for (int32 i = 0; i < senders; i++) {
		Finish(sending[i]);
	}
	channels.Close(exchange.channel);
	for (int32 i = 0; i < receivers; i++) {
		Finish(receiving[i]);
	}
	int32 wrong = 0;
	for (int32 i = 0; i < senders * perSender; i++) {
		wrong += atomic.LoadInt32(&exchange.lookups[i].received) != 1;
	}
	Check(wrong == 0);
	channels.Delete(&exchange.channel);
	Check(exchange.channel == nil);
}

// ~~~~ one thread

Test(cframework/concurrency/channels, MessagesComeOutInTheOrderTheyWentIn) {
	ChannelRef channel = LookupChannelNew(memory.System(), 4);
	Lookup lookups[3] = {{.Id = 1}, {.Id = 2}, {.Id = 3}};
	for (int32 i = 0; i < 3; i++) {
		LookupRef lookup = &lookups[i];
		LookupChannelSend(channel, &lookup);
		Check(lookup == nil);  // handed over
	}
	for (int32 i = 0; i < 3; i++) {
		LookupRef lookup = nil;
		Check(LookupChannelReceive(channel, &lookup) == nil);
		Check(lookup == &lookups[i]);
	}
	channels.Delete(&channel);
	Check(channel == nil);
	channels.Delete(&channel);  // deleting nil does nothing
}

Test(cframework/concurrency/channels, TheRingWrapsAround) {
	ChannelRef channel = LookupChannelNew(memory.System(), 3);
	Lookup lookups[10];
	int32 wrong = 0;
	for (int32 i = 0; i < 10; i++) {
		LookupRef lookup = &lookups[i];
		LookupChannelSend(channel, &lookup);
		if (i >= 1) {
			Check(LookupChannelReceive(channel, &lookup) == nil);
			wrong += lookup != &lookups[i - 1];
		}
	}
	LookupRef last;
	Check(LookupChannelReceive(channel, &last) == nil);
	Check(last == &lookups[9]);
	Check(wrong == 0);
	channels.Delete(&channel);
}

Test(cframework/concurrency/channels, ATimeoutOfZeroOnlyTries) {
	ChannelRef channel = LookupChannelNew(memory.System(), 1);
	Lookup lookups[2];
	LookupRef received = &lookups[1];
	Check(LookupChannelReceiveTimeout(channel, &received, 0) == errors.Timeout);
	Check(received == nil);	 // nil on an error
	LookupRef first = &lookups[0];
	Check(LookupChannelSendTimeout(channel, &first, 0) == nil);
	Check(first == nil);
	LookupRef second = &lookups[1];
	Check(LookupChannelSendTimeout(channel, &second, 0) == errors.Timeout);  // full
	Check(second == &lookups[1]);								   // still the sender's
	Check(LookupChannelReceiveTimeout(channel, &received, 0) == nil);
	Check(received == &lookups[0]);
	channels.Delete(&channel);
}

Test(cframework/concurrency/channels, WaitsTimeOut) {
	ChannelRef channel = LookupChannelNew(memory.System(), 1);
	Lookup lookups[2];
	LookupRef received;
	Instant started = chrono.Now();
	Check(LookupChannelReceiveTimeout(channel, &received, 20 * chrono.Millisecond) == errors.Timeout);
	Check(chrono.Since(started) >= 20 * chrono.Millisecond);
	LookupRef first = &lookups[0];
	LookupChannelSend(channel, &first);
	LookupRef second = &lookups[1];
	started = chrono.Now();
	Check(LookupChannelSendTimeout(channel, &second, 20 * chrono.Millisecond) == errors.Timeout);
	Check(chrono.Since(started) >= 20 * chrono.Millisecond);
	Check(second == &lookups[1]);
	Check(LookupChannelReceiveTimeout(channel, &received, 20 * chrono.Millisecond) == nil);
	Check(received == &lookups[0]);
	channels.Delete(&channel);
}

Test(cframework/concurrency/channels, AClosedChannelGivesWhatIsLeftThenSaysClosed) {
	ChannelRef channel = LookupChannelNew(memory.System(), 4);
	Lookup lookup = {.Id = 7};
	LookupRef sent = &lookup;
	LookupChannelSend(channel, &sent);
	channels.Close(channel);
	LookupRef received;
	Check(LookupChannelReceive(channel, &received) == nil);
	Check(received == &lookup);
	Check(LookupChannelReceive(channel, &received) == channels.ErrClosed);
	Check(received == nil);
	Check(LookupChannelReceiveTimeout(channel, &received, 0) == channels.ErrClosed);
	Check(LookupChannelReceiveTimeout(channel, &received, 1 * chrono.Second) == channels.ErrClosed);  // at once, not after a second
	channels.Delete(&channel);
}

Test(cframework/concurrency/channels, ChannelMistakesPanic) {
	ChannelRef channel = LookupChannelNew(memory.System(), 4);
	Lookup lookup = {};
	LookupRef sent = &lookup;
	uint64 number = 0;
	uint64Ref wrongType = &number;
	CheckPanics("a message of another type than the channel carries", uint64ChannelSend(channel, &wrongType));
	LookupChannelSend(channel, &sent);
	CheckPanics("deleting a channel that still holds messages", channels.Delete(&channel));
	LookupRef received;
	Check(LookupChannelReceive(channel, &received) == nil);
	channels.Close(channel);
	sent = &lookup;
	CheckPanics("sending on a closed channel", LookupChannelSend(channel, &sent));
	CheckPanics("closing a closed channel", channels.Close(channel));
	channels.Delete(&channel);
}

Test(cframework/concurrency/channels, ChannelNewReportsOutOfMemory) {
	MemoryCheckRef check = memory.NewCheck(memory.System());
	for (usize failing = 1; failing <= 4; failing++) {	// the channel, its mutex, its two conditions
		memory.CheckFailAllocation(check, failing);
		Check(LookupChannelNew(memory.CheckAllocator(check), 8) == nil);
	}
	Check(LookupChannelNew(memory.CheckAllocator(check), usizeMax / 2) == nil);  // its ring would not fit memory
	Check(memory.CheckReport(check) == 0);
	memory.DeleteCheck(&check);
}

Test(cframework/concurrency/channels, AnArenaDeletesItsChannels) {
	MemoryCheckRef check = memory.NewCheck(memory.System());
	ArenaRef arena = memory.NewArena(memory.CheckAllocator(check));
	Check(LookupChannelNew(memory.ArenaAllocator(arena), 16) != nil);
	ChannelRef deletedFirst = LookupChannelNew(memory.ArenaAllocator(arena), 0);
	channels.Delete(&deletedFirst);
	memory.DeleteArena(&arena);
	Check(memory.CheckReport(check) == 0);
	memory.DeleteCheck(&check);
}

// ~~~~ hand-over: capacity 0

Test(cframework/concurrency/channels, AHandOverWaitsForTheReceiver) {
	Exchange* exchange = NewValue(memory.System(), Exchange);
	exchange->channel = LookupChannelNew(memory.System(), 0);
	exchange->nap = 20 * chrono.Millisecond;
	Instant started = chrono.Now();	 // before the receiver starts its nap
	ThreadRef receiver = Start(ReceiveOnce, exchange);
	LookupRef lookup = &exchange->lookups[0];
	LookupChannelSend(exchange->channel, &lookup);
	Check(chrono.Since(started) >= 20 * chrono.Millisecond);	// returned only once the receiver took it
	Check(lookup == nil);
	Finish(receiver);
	Check(exchange->result == nil);
	Check(exchange->received == &exchange->lookups[0]);
	channels.Delete(&exchange->channel);
	DeleteValue(memory.System(), &exchange);
}

Test(cframework/concurrency/channels, AHandOverWithNobodyWaitingTimesOut) {
	ChannelRef channel = LookupChannelNew(memory.System(), 0);
	Lookup lookup = {};
	LookupRef sent = &lookup;
	Check(LookupChannelSendTimeout(channel, &sent, 0) == errors.Timeout);
	Check(sent == &lookup);
	Instant started = chrono.Now();
	Check(LookupChannelSendTimeout(channel, &sent, 20 * chrono.Millisecond) == errors.Timeout);
	Check(chrono.Since(started) >= 20 * chrono.Millisecond);
	Check(sent == &lookup);	 // taken back: still the sender's
	LookupRef received;
	Check(LookupChannelReceiveTimeout(channel, &received, 0) == errors.Timeout);  // nothing was left behind
	channels.Delete(&channel);
}

Test(cframework/concurrency/channels, TryingAHandOverWorksWhenAReceiverWaits) {
	Exchange* exchange = NewValue(memory.System(), Exchange);
	exchange->channel = LookupChannelNew(memory.System(), 0);
	ThreadRef receiver = Start(ReceiveOnce, exchange);
	LookupRef lookup = &exchange->lookups[3];
	error err = errors.Timeout;
	for (int32 attempt = 0; attempt < 2000 && err != nil; attempt++) {	 // until the receiver is waiting
		err = LookupChannelSendTimeout(exchange->channel, &lookup, 0);
		if (err != nil) {
			chrono.Sleep(1 * chrono.Millisecond);
		}
	}
	Check(err == nil);
	Check(lookup == nil);
	Finish(receiver);
	Check(exchange->received == &exchange->lookups[3]);
	channels.Delete(&exchange->channel);
	DeleteValue(memory.System(), &exchange);
}

// ~~~~ many threads

Test(cframework/concurrency/channels, ManySendersAndReceiversShareABufferedChannel) { SendAndReceiveFromMany(8); }

Test(cframework/concurrency/channels, ManySendersAndReceiversShareAHandOver) { SendAndReceiveFromMany(0); }

Test(cframework/concurrency/channels, ClosingWakesWaitingReceivers) {
	Exchange* exchange = NewValue(memory.System(), Exchange);
	exchange->channel = LookupChannelNew(memory.System(), 2);
	ThreadRef receiver = Start(ReceiveOnce, exchange);
	chrono.Sleep(10 * chrono.Millisecond);
	channels.Close(exchange->channel);
	Finish(receiver);
	Check(exchange->result == channels.ErrClosed);
	Check(exchange->received == nil);
	channels.Delete(&exchange->channel);
	DeleteValue(memory.System(), &exchange);
}
