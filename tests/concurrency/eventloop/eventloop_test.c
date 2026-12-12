// sigaction, to see what a signal does before and after it is watched; asked for before any system header
#define _GNU_SOURCE

#include <cframework/testing>

#include <cframework/chrono>
#include <cframework/concurrency/channels>
#include <cframework/concurrency/eventloop>
#include <cframework/concurrency/threads>
#include <cframework/memory>
#include <cframework/network/net>

#if defined(cframework_os_unix)
#include <signal.h>
#endif

static AllocatorRef Memory(void) { return memory.System(); }

static EventLoopRef Loop(void) {
	EventLoopRef loop = eventloop.New(Memory());
	Check(loop != nil);
	return loop;
}

// ~~~~ running and stopping

Test(cframework/concurrency/eventloop, NothingToWatchReturnsAtOnce) {
	EventLoopRef loop = Loop();
	Check(eventloop.Run(loop) == nil);
	eventloop.Delete(&loop);
	Check(loop == nil);
}

typedef struct {
	EventLoopRef loop;
	int32 count;
	int32 stopAt;
	Instant times[8];
	TimerRef timer;
	TimerRef other;
} Counter;
DefineRef(Counter);

static void CountAndStop(pointer context) {
	CounterRef counter = context;
	if (++counter->count == counter->stopAt) {
		eventloop.Stop(counter->loop);
	}
}

Test(cframework/concurrency/eventloop, StopInsideACallbackThenRunAgain) {
	Counter counter = {.loop = Loop(), .stopAt = 3};
	counter.timer = eventloop.NewTimer(counter.loop, 0, chrono.Millisecond, CountAndStop, &counter);
	Check(eventloop.Run(counter.loop) == nil);
	Check(counter.count == 3);
	counter.stopAt = 6;	 // a second run goes on where the first stopped
	Check(eventloop.Run(counter.loop) == nil);
	Check(counter.count == 6);
	eventloop.Delete(&counter.loop);	 // with its timer
}

static error StopSoon(pointer context) {
	chrono.Sleep(20 * chrono.Millisecond);
	eventloop.Stop(context);
	return nil;
}

static void Never(pointer context) { ((CounterRef)context)->count++; }

Test(cframework/concurrency/eventloop, StopFromAnotherThread) {
	Counter counter = {.loop = Loop()};
	counter.timer = eventloop.NewTimer(counter.loop, 10 * chrono.Second, 0, Never, &counter);
	ThreadRef thread = threads.New(Memory(), StopSoon, counter.loop, (ThreadOptions){});
	Instant started = chrono.Now();
	Check(eventloop.Run(counter.loop) == nil);
	Check(chrono.Since(started) < 5 * chrono.Second);
	Check(counter.count == 0);
	Check(threads.Wait(thread) == nil);
	threads.Delete(&thread);
	eventloop.DeleteTimer(&counter.timer);
	eventloop.Delete(&counter.loop);
}

// ~~~~ timers

typedef struct {
	int32 order[8];
	int32 count;
} Arrivals;
DefineRef(Arrivals);

typedef struct {
	ArrivalsRef arrivals;
	int32 id;
} Arrival;
DefineRef(Arrival);

static void Arrive(pointer context) {
	ArrivalRef arrival = context;
	arrival->arrivals->order[arrival->arrivals->count++] = arrival->id;
}

Test(cframework/concurrency/eventloop, TimersRunInTheOrderTheyAreDue) {
	EventLoopRef loop = Loop();
	Arrivals arrivals = {{}, 0};
	Arrival a[5] = {{&arrivals, 1}, {&arrivals, 2}, {&arrivals, 3}, {&arrivals, 4}, {&arrivals, 5}};
	// made out of order, 100 ms apart, so even a slow machine makes them all before the first is due
	eventloop.NewTimer(loop, 300 * chrono.Millisecond, 0, Arrive, &a[2]);
	eventloop.NewTimer(loop, 0, 0, Arrive, &a[3]);
	eventloop.NewTimer(loop, 100 * chrono.Millisecond, 0, Arrive, &a[0]);
	eventloop.NewTimer(loop, 0, 0, Arrive, &a[4]);
	eventloop.NewTimer(loop, 200 * chrono.Millisecond, 0, Arrive, &a[1]);
	Check(eventloop.Run(loop) == nil);  // ran once each: nothing left to wait for
	Check(arrivals.count == 5);
	int32 expected[5] = {4, 5, 1, 2, 3};
	Check(memcmp(arrivals.order, expected, sizeof(expected)) == 0);
	eventloop.Delete(&loop);
}

static void CountToFiveThenDelete(pointer context) {
	CounterRef counter = context;
	counter->times[counter->count] = chrono.Now();
	if (++counter->count == 5) {
		eventloop.DeleteTimer(&counter->timer);  // its own
	}
}

// the fifth run is due 8 ms after the start; after a late run the next may come sooner, back on schedule
Test(cframework/concurrency/eventloop, ARepeatingTimerRunsUntilDeleted) {
	Counter counter = {.loop = Loop()};
	Instant started = chrono.Now();
	counter.timer = eventloop.NewTimer(counter.loop, 0, 2 * chrono.Millisecond, CountToFiveThenDelete, &counter);
	Check(eventloop.Run(counter.loop) == nil);
	Check(counter.count == 5 && counter.timer == nil);
	Check(counter.times[4].nanoseconds - started.nanoseconds >= 8 * chrono.Millisecond);
	eventloop.Delete(&counter.loop);
}

static void LateOnce(pointer context) {
	CounterRef counter = context;
	counter->times[counter->count] = chrono.Now();
	if (++counter->count == 1) {
		chrono.Sleep(35 * chrono.Millisecond);  // misses three turns
	} else if (counter->count == 3) {
		eventloop.DeleteTimer(&counter->timer);
	}
}

Test(cframework/concurrency/eventloop, ALateTimerRunsOnceRatherThanCatchingUp) {
	Counter counter = {.loop = Loop()};
	counter.timer = eventloop.NewTimer(counter.loop, 0, 10 * chrono.Millisecond, LateOnce, &counter);
	Check(eventloop.Run(counter.loop) == nil);
	Check(counter.count == 3);
	Check(counter.times[1].nanoseconds - counter.times[0].nanoseconds >= 35 * chrono.Millisecond);
	Check(counter.times[2].nanoseconds - counter.times[1].nanoseconds >= 5 * chrono.Millisecond);	// not at once
	eventloop.Delete(&counter.loop);
}

static void PushBack(pointer context) {
	CounterRef counter = context;
	eventloop.ResetTimer(counter->other, 60 * chrono.Millisecond, 0);
}

static void Mark(pointer context) {
	CounterRef counter = context;
	counter->times[counter->count++] = chrono.Now();
}

Test(cframework/concurrency/eventloop, TimerChangePushesADeadlineBack) {
	Counter counter = {.loop = Loop()};
	Instant started = chrono.Now();
	counter.other = eventloop.NewTimer(counter.loop, 20 * chrono.Millisecond, 0, Mark, &counter);
	eventloop.NewTimer(counter.loop, 5 * chrono.Millisecond, 0, PushBack, &counter);
	Check(eventloop.Run(counter.loop) == nil);
	Check(counter.count == 1);
	Check(counter.times[0].nanoseconds - started.nanoseconds >= 60 * chrono.Millisecond);
	eventloop.Delete(&counter.loop);
}

static void StartAgain(pointer context) {
	CounterRef counter = context;
	eventloop.ResetTimer(counter->other, chrono.Millisecond, 0);
}

Test(cframework/concurrency/eventloop, ATimerThatRanCanBeStartedAgain) {
	Counter counter = {.loop = Loop()};
	counter.other = eventloop.NewTimer(counter.loop, 0, 0, Mark, &counter);
	eventloop.NewTimer(counter.loop, 20 * chrono.Millisecond, 0, StartAgain, &counter);
	Check(eventloop.Run(counter.loop) == nil);
	Check(counter.count == 2);
	eventloop.Delete(&counter.loop);
}

static void DeleteTheOther(pointer context) {
	CounterRef counter = context;
	eventloop.DeleteTimer(&counter->other);
}

Test(cframework/concurrency/eventloop, ACallbackDeletesAnotherTimer) {
	Counter counter = {.loop = Loop()};
	counter.other = eventloop.NewTimer(counter.loop, 20 * chrono.Millisecond, 0, Mark, &counter);
	counter.timer = eventloop.NewTimer(counter.loop, 0, 0, DeleteTheOther, &counter);
	Check(eventloop.Run(counter.loop) == nil);
	Check(counter.count == 0 && counter.other == nil);
	eventloop.DeleteTimer(&counter.timer);
	eventloop.Delete(&counter.loop);
}

// ~~~~ channels

typedef struct {
	int32 Id;
} Message;
DefineRef(Message);
DefineChannel(Message);

enum { messageCount = 300 };

typedef struct {
	ChannelRef channel;
	Message messages[messageCount];
	int32 received;
	int32 inOrder;
	int32 nils;
	ChannelWatchRef watch;
} Mail;
DefineRef(Mail);

static error SendAll(pointer context) {
	MailRef mail = context;
	for (int32 i = 0; i < messageCount; i++) {
		MessageRef message = &mail->messages[i];
		message->Id = i;
		MessageChannelSend(mail->channel, &message);
	}
	channels.Close(mail->channel);
	return nil;
}

static void Receive(pointer context, pointer message) {
	MailRef mail = context;
	if (message == nil) {
		mail->nils++;
		return;
	}
	MessageRef got = message;
	mail->inOrder += got->Id == mail->received;
	mail->received++;
}

Test(cframework/concurrency/eventloop, MessagesFromAnotherThreadArrive) {
	EventLoopRef loop = Loop();
	static Mail mail;
	mail = (Mail){};
	mail.channel = MessageChannelNew(Memory(), 4);  // smaller than what is sent: the sender waits on the loop
	mail.watch = eventloop.NewChannelWatch(loop, mail.channel, Receive, &mail);
	ThreadRef sender = threads.New(Memory(), SendAll, &mail, (ThreadOptions){});
	Check(eventloop.Run(loop) == nil);  // until the channel is closed and empty
	Check(threads.Wait(sender) == nil);
	threads.Delete(&sender);
	Check(mail.received == messageCount && mail.inOrder == messageCount);
	Check(mail.nils == 1);
	eventloop.DeleteChannelWatch(&mail.watch);
	channels.Delete(&mail.channel);
	eventloop.Delete(&loop);
}

Test(cframework/concurrency/eventloop, MessagesSentBeforeTheWatchArriveToo) {
	EventLoopRef loop = Loop();
	static Mail mail;
	mail = (Mail){};
	mail.channel = MessageChannelNew(Memory(), 8);
	for (int32 i = 0; i < 3; i++) {
		MessageRef message = &mail.messages[i];
		message->Id = i;
		MessageChannelSend(mail.channel, &message);
	}
	channels.Close(mail.channel);
	mail.watch = eventloop.NewChannelWatch(loop, mail.channel, Receive, &mail);
	Check(eventloop.Run(loop) == nil);
	Check(mail.received == 3 && mail.nils == 1);
	eventloop.DeleteChannelWatch(&mail.watch);
	channels.Delete(&mail.channel);
	eventloop.Delete(&loop);
}

// one callback empties and deletes another channel with its watch: the loop must not touch that channel again in the
// same round, though the watch is freed only at the round's end
typedef struct {
	ChannelRef channels[2];
	ChannelWatchRef watches[2];
	int32 calls;
} Pair2;
DefineRef(Pair2);

typedef struct {
	Pair2Ref pair;
	usize index;
} Side;
DefineRef(Side);

static void DeleteTheOtherChannel(pointer context, pointer message) {
	(void)message;
	SideRef side = context;
	Pair2Ref pair = side->pair;
	usize other = 1 - side->index;
	pair->calls++;
	MessageRef left = nil;
	Check(MessageChannelReceiveTimeout(pair->channels[other], &left, 0) == nil);  // its watch has not run: it never will
	eventloop.DeleteChannelWatch(&pair->watches[other]);
	channels.Delete(&pair->channels[other]);
	eventloop.DeleteChannelWatch(&pair->watches[side->index]);
}

Test(cframework/concurrency/eventloop, AChannelDeletedWithItsWatchInARoundIsNotTouchedAgain) {
	EventLoopRef loop = Loop();
	static Message messages[2];
	static Pair2 pair;
	static Side sides[2];
	pair = (Pair2){};
	for (usize i = 0; i < 2; i++) {
		sides[i] = (Side){&pair, i};
		pair.channels[i] = MessageChannelNew(Memory(), 1);
		MessageRef message = &messages[i];
		MessageChannelSend(pair.channels[i], &message);
		pair.watches[i] = eventloop.NewChannelWatch(loop, pair.channels[i], DeleteTheOtherChannel, &sides[i]);
	}
	Check(eventloop.Run(loop) == nil);	// AddressSanitizer would see a read of the deleted channel
	Check(pair.calls == 1);
	for (usize i = 0; i < 2; i++) {
		if (pair.channels[i] != nil) {
			channels.Delete(&pair.channels[i]);	 // the one whose watch ran: its message was taken
		}
	}
	eventloop.Delete(&loop);
}

// ~~~~ signals

typedef struct {
	EventLoopRef loop;
	int32 hangUps;
	int32 terminates;
} Signals;
DefineRef(Signals);

static void IgnoreSignal(pointer context, Signal signal) {
	(void)context;
	(void)signal;
}

Test(cframework/concurrency/eventloop, OneLoopWatchesSignals) {
	EventLoopRef first = Loop();
	EventLoopRef second = Loop();
	SignalWatchRef watch = eventloop.NewSignalWatch(first, eventloop.SignalHangUp, IgnoreSignal, nil);
	Check(watch != nil);
	SignalWatchRef another = eventloop.NewSignalWatch(first, eventloop.SignalInterrupt, IgnoreSignal, nil);	 // the same loop: fine
	CheckPanics("another event loop watches signals", eventloop.NewSignalWatch(second, eventloop.SignalTerminate, IgnoreSignal, nil));
	eventloop.DeleteSignalWatch(&watch);
	eventloop.DeleteSignalWatch(&another);
	watch = eventloop.NewSignalWatch(second, eventloop.SignalTerminate, IgnoreSignal, nil);  // the first has none left: the second may
	Check(watch != nil);
	eventloop.DeleteSignalWatch(&watch);
	eventloop.Delete(&first);
	eventloop.Delete(&second);
}

#if defined(cframework_os_unix)

static void OnHangUp(pointer context, Signal signal) {
	SignalsRef signals = context;
	Check(signal == eventloop.SignalHangUp);
	signals->hangUps++;
	raise(SIGTERM);	 // handled by the loop too: it must not end the process
}

static void OnTerminate(pointer context, Signal signal) {
	SignalsRef signals = context;
	Check(signal == eventloop.SignalTerminate);
	signals->terminates++;
	eventloop.Stop(signals->loop);
}

static void RaiseHangUp(pointer context) {
	(void)context;
	raise(SIGHUP);
}

static bool Default(int number) {
	struct sigaction now;
	return sigaction(number, nil, &now) == 0 && now.sa_handler == SIG_DFL;
}

Test(cframework/concurrency/eventloop, SignalsReachTheLoop) {
	Signals signals = {.loop = Loop()};
	SignalWatchRef hangUp = eventloop.NewSignalWatch(signals.loop, eventloop.SignalHangUp, OnHangUp, &signals);
	SignalWatchRef terminate = eventloop.NewSignalWatch(signals.loop, eventloop.SignalTerminate, OnTerminate, &signals);
	Check(!Default(SIGHUP) && !Default(SIGTERM));
	TimerRef timer = eventloop.NewTimer(signals.loop, 0, 0, RaiseHangUp, nil);
	Check(eventloop.Run(signals.loop) == nil);
	Check(signals.hangUps == 1 && signals.terminates == 1);
	eventloop.DeleteSignalWatch(&hangUp);
	eventloop.DeleteSignalWatch(&terminate);
	Check(Default(SIGHUP) && Default(SIGTERM));	 // what they did before
	eventloop.DeleteTimer(&timer);
	eventloop.Delete(&signals.loop);
}

#endif

// ~~~~ socket watches

static Address LocalOf(SocketRef socket) {
	Address address = {};
	Check(net.LocalAddress(socket, &address) == nil);
	return address;
}

static SocketRef Udp(void) {
	SocketRef socket = nil;
	Check(net.NewSocket(Memory(), &socket, net.Udp, net.IPv4) == nil);
	Check(net.Bind(socket, net.LoopbackAddress(net.IPv4, 0)) == nil);
	return socket;
}

typedef struct {
	SocketRef a;
	SocketRef b;
	SocketWatchRef watchA;
	SocketWatchRef watchB;
	int32 pings;
	int32 pongs;
	int32 calls;
	error last;	 // what the last receive returned
} Pair;
DefineRef(Pair);

static void OnPing(pointer context, Readiness ready) {
	PairRef pair = context;
	Check(ready == eventloop.ReadyToRead);
	byte buffer[16];
	usize count;
	Address from;
	error err;
	while ((err = net.ReceiveFrom(pair->b, NewArrayOf(byte, buffer), &count, &from)) == nil) {
		pair->pings++;
		Check(net.SendStringTo(pair->b, NewStringOf("pong"), from) == nil);
	}
	pair->last = err;  // what a loop gets instead of waiting
}

static void OnPong(pointer context, Readiness ready) {
	(void)ready;
	PairRef pair = context;
	byte buffer[16];
	usize count;
	Check(net.Receive(pair->a, NewArrayOf(byte, buffer), &count) == nil);
	if (++pair->pongs == 3) {
		net.DeleteWatch(&pair->watchA);  // its own
		net.DeleteWatch(&pair->watchB);  // and the other: nothing is left, Run returns
	} else {
		Check(net.SendString(pair->a, NewStringOf("ping"), nil) == nil);
	}
}

Test(cframework/concurrency/eventloop, DatagramsGoBackAndForthOnALoop) {
	EventLoopRef loop = Loop();
	Pair pair = {.a = Udp(), .b = Udp()};
	Check(net.Connect(pair.a, LocalOf(pair.b)) == nil);
	pair.watchA = net.NewWatch(loop, pair.a, eventloop.ReadyToRead, OnPong, &pair);
	pair.watchB = net.NewWatch(loop, pair.b, eventloop.ReadyToRead, OnPing, &pair);
	Check(pair.watchA != nil && pair.watchB != nil);
	Check(net.SendString(pair.a, NewStringOf("ping"), nil) == nil);
	Check(eventloop.Run(loop) == nil);
	Check(pair.pings == 3 && pair.pongs == 3);
	Check(pair.last == net.ErrWouldBlock);
	Check(pair.watchA == nil && pair.watchB == nil);
	net.DeleteSocket(&pair.a);	// the watches are gone: the sockets can go
	net.DeleteSocket(&pair.b);
	eventloop.Delete(&loop);
}

static void ReadOne(pointer context, Readiness ready) {
	(void)ready;
	PairRef pair = context;
	byte buffer[16];
	usize count;
	Address from;
	Check(net.ReceiveFrom(pair->b, NewArrayOf(byte, buffer), &count, &from) == nil);
	if (++pair->calls == 3) {
		net.DeleteWatch(&pair->watchB);
	}
}

// level-triggered: a callback that takes one of three datagrams is called again for the rest
Test(cframework/concurrency/eventloop, AWatchIsToldAgainWhileReady) {
	EventLoopRef loop = Loop();
	Pair pair = {.a = Udp(), .b = Udp()};
	for (int32 i = 0; i < 3; i++) {
		Check(net.SendStringTo(pair.a, NewStringOf("one"), LocalOf(pair.b)) == nil);
	}
	pair.watchB = net.NewWatch(loop, pair.b, eventloop.ReadyToRead, ReadOne, &pair);
	Check(eventloop.Run(loop) == nil);
	Check(pair.calls == 3);
	net.DeleteSocket(&pair.a);
	net.DeleteSocket(&pair.b);
	eventloop.Delete(&loop);
}

static void DeleteBoth(pointer context, Readiness ready) {
	(void)ready;
	PairRef pair = context;
	pair->calls++;
	net.DeleteWatch(&pair->watchA);
	net.DeleteWatch(&pair->watchB);
}

// both are ready in the same round; the first callback deletes the second's watch, whose event is already in hand
Test(cframework/concurrency/eventloop, AWatchDeletedInTheSameRoundIsNotCalled) {
	EventLoopRef loop = Loop();
	Pair pair = {.a = Udp(), .b = Udp()};
	SocketRef sender = Udp();
	Check(net.SendStringTo(sender, NewStringOf("x"), LocalOf(pair.a)) == nil);
	Check(net.SendStringTo(sender, NewStringOf("y"), LocalOf(pair.b)) == nil);
	chrono.Sleep(10 * chrono.Millisecond);  // both have arrived
	pair.watchA = net.NewWatch(loop, pair.a, eventloop.ReadyToRead, DeleteBoth, &pair);
	pair.watchB = net.NewWatch(loop, pair.b, eventloop.ReadyToRead, DeleteBoth, &pair);
	Check(eventloop.Run(loop) == nil);
	Check(pair.calls == 1);
	net.DeleteSocket(&pair.a);
	net.DeleteSocket(&pair.b);
	net.DeleteSocket(&sender);
	eventloop.Delete(&loop);
}

static void Writable(pointer context, Readiness ready) {
	PairRef pair = context;
	Check(ready == eventloop.ReadyToWrite);
	pair->calls++;
	net.ChangeWatch(pair->watchA, 0);	 // wants nothing more: the loop has nothing left
}

Test(cframework/concurrency/eventloop, AWatchThatWantsNothingKeepsNoLoopRunning) {
	EventLoopRef loop = Loop();
	Pair pair = {.a = Udp()};
	pair.watchA = net.NewWatch(loop, pair.a, eventloop.ReadyToWrite, Writable, &pair);
	Check(eventloop.Run(loop) == nil);
	Check(pair.calls == 1);
	net.DeleteWatch(&pair.watchA);
	net.DeleteSocket(&pair.a);
	eventloop.Delete(&loop);
}

// ~~~~ TCP on a loop: connecting, accepting, sends held up by a slow reader

enum { streamSize = 1 << 20 };

static byte Pattern(usize i) { return (byte)(i * 13 + i / 241); }

typedef struct {
	EventLoopRef loop;
	SocketRef listener;
	SocketRef client;
	SocketRef server;
	SocketWatchRef listening;
	SocketWatchRef clientWatch;
	SocketWatchRef serverWatch;
	Address address;
	byteArray outgoing;
	usize sent;
	usize received;
	bool same;
	bool connected;
	int32 heldUp;  // sends that could not take everything
	error refused;
} Stream;
DefineRef(Stream);

static void ClientReady(pointer context, Readiness ready);

static void ServerReady(pointer context, Readiness ready) {
	(void)ready;
	StreamRef stream = context;
	byte buffer[4096];
	for (;;) {
		usize count = 0;
		error err = net.Receive(stream->server, NewArrayOf(byte, buffer), &count);
		if (err == net.ErrWouldBlock) {
			return;
		}
		Check(err == nil);
		if (err != nil || count == 0) {	 // the client closed: all is in
			net.DeleteWatch(&stream->serverWatch);
			net.DeleteSocket(&stream->server);
			return;
		}
		for (usize i = 0; i < count; i++) {
			stream->same = stream->same && buffer[i] == Pattern(stream->received + i);
		}
		stream->received += count;
	}
}

static void Accept(pointer context, Readiness ready) {
	(void)ready;
	StreamRef stream = context;
	Address from;
	error err = net.Accept(stream->listener, Memory(), &stream->server, &from);
	if (err == net.ErrWouldBlock) {
		return;
	}
	Check(err == nil);
	Check(net.SetBufferSizes(stream->server, 16 * 1024, 0) == nil);	// a slow reader: sends get held up
	stream->serverWatch = net.NewWatch(stream->loop, stream->server, eventloop.ReadyToRead, ServerReady, stream);
	net.DeleteWatch(&stream->listening);	// one connection is all this test wants
}

// in pieces, as a loop writing what it has does: Windows takes one send of any size while its buffer has room,
// so only the pieces after the first find it full
static void SendMore(StreamRef stream) {
	while (stream->sent < stream->outgoing.Length) {
		usize sent = 0;
		usize end = stream->sent + 64 * 1024 < stream->outgoing.Length ? stream->sent + 64 * 1024 : stream->outgoing.Length;
		error err = net.Send(stream->client, byteArrayView(part(stream->outgoing, stream->sent, end)), &sent);
		stream->sent += sent;
		if (err == net.ErrWouldBlock) {
			stream->heldUp++;
			return;	 // the watch says when there is room
		}
		Check(err == nil);
		if (err != nil) {
			break;
		}
	}
	net.DeleteWatch(&stream->clientWatch);
	net.DeleteSocket(&stream->client);	// closing: the server reads to the end
}

static void ClientReady(pointer context, Readiness ready) {
	StreamRef stream = context;
	Check(ready == eventloop.ReadyToWrite);
	if (!stream->connected) {
		error err = net.Connect(stream->client, stream->address);	 // asked again: how did it go?
		if (err == net.ErrWouldBlock) {
			return;
		}
		Check(err == nil);
		stream->connected = true;
	}
	SendMore(stream);
}

static void StartClient(pointer context) {
	StreamRef stream = context;
	Check(net.NewSocket(Memory(), &stream->client, net.Tcp, net.IPv4) == nil);
	Check(net.SetBufferSizes(stream->client, 0, 16 * 1024) == nil);
	error err = net.Connect(stream->client, stream->address);
	Check(err == net.ErrWouldBlock || err == nil);	// in event-loop code a connection is started, not waited for
	stream->connected = err == nil;
	stream->clientWatch = net.NewWatch(stream->loop, stream->client, eventloop.ReadyToWrite, ClientReady, stream);
}

Test(cframework/concurrency/eventloop, AStreamFlowsOnALoop) {
	static Stream stream;
	stream = (Stream){.loop = Loop(), .same = true};
	Check(net.Listen(Memory(), net.Tcp, NewStringOf("127.0.0.1:0"), (ListenOptions){}, &stream.listener) == nil);
	stream.address = LocalOf(stream.listener);
	stream.outgoing = byteArrayNew(Memory(), streamSize);
	for (usize i = 0; i < stream.outgoing.Length; i++) {
		stream.outgoing.Data[i] = Pattern(i);
	}
	stream.listening = net.NewWatch(stream.loop, stream.listener, eventloop.ReadyToRead, Accept, &stream);
	eventloop.NewTimer(stream.loop, 0, 0, StartClient, &stream);
	Check(eventloop.Run(stream.loop) == nil);
	Check(stream.sent == streamSize && stream.received == streamSize && stream.same);
	Check(stream.heldUp > 0);
	Check(stream.client == nil && stream.server == nil);
	byteArrayDelete(Memory(), &stream.outgoing);
	net.DeleteSocket(&stream.listener);
	eventloop.Delete(&stream.loop);
}

static void RefusedReady(pointer context, Readiness ready) {
	(void)ready;
	StreamRef stream = context;
	error err = net.Connect(stream->client, stream->address);
	if (err == net.ErrWouldBlock) {
		return;
	}
	stream->refused = err;
	net.DeleteWatch(&stream->clientWatch);
}

static void ConnectToNothing(pointer context) {
	StreamRef stream = context;
	Check(net.NewSocket(Memory(), &stream->client, net.Tcp, net.IPv4) == nil);
	error err = net.Connect(stream->client, stream->address);
	if (err != net.ErrWouldBlock) {
		stream->refused = err;	// some systems know at once
		return;
	}
	stream->clientWatch = net.NewWatch(stream->loop, stream->client, eventloop.ReadyToWrite, RefusedReady, stream);
}

Test(cframework/concurrency/eventloop, ARefusedConnectionShowsOnALoop) {
	static Stream stream;
	stream = (Stream){.loop = Loop()};
	SocketRef probe = nil;  // a port the OS gives out and takes back: nothing listens
	Check(net.NewSocket(Memory(), &probe, net.Tcp, net.IPv4) == nil);
	Check(net.Bind(probe, net.LoopbackAddress(net.IPv4, 0)) == nil);
	stream.address = LocalOf(probe);
	net.DeleteSocket(&probe);
	eventloop.NewTimer(stream.loop, 0, 0, ConnectToNothing, &stream);
	Check(eventloop.Run(stream.loop) == nil);
	Check(stream.refused == net.ErrConnectionRefused);
	net.DeleteSocket(&stream.client);
	eventloop.Delete(&stream.loop);
}

// ~~~~ ownership

static void Nothing(pointer context, Readiness ready) {
	(void)context;
	(void)ready;
}

static void NoMessage(pointer context, pointer message) {
	(void)context;
	(void)message;
}

Test(cframework/concurrency/eventloop, DeletingALoopLetsItsSocketsAndChannelsGo) {
	EventLoopRef loop = Loop();
	SocketRef socket = Udp();
	ChannelRef channel = MessageChannelNew(Memory(), 4);
	SocketWatchRef watch = net.NewWatch(loop, socket, eventloop.ReadyToRead, Nothing, nil);
	ChannelWatchRef channelWatch = eventloop.NewChannelWatch(loop, channel, NoMessage, nil);
	eventloop.NewTimer(loop, chrono.Second, chrono.Second, Never, nil);
	Check(watch != nil && channelWatch != nil);
	eventloop.Delete(&loop);	 // with all three
	net.DeleteSocket(&socket);	 // no longer watched
	channels.Delete(&channel);
}

Test(cframework/concurrency/eventloop, AWatchedSocketCannotBeDeleted) {
	EventLoopRef loop = Loop();
	SocketRef socket = Udp();
	SocketWatchRef watch = net.NewWatch(loop, socket, eventloop.ReadyToRead, Nothing, nil);
	CheckPanics("deleting a socket that is watched", net.DeleteSocket(&socket));
	net.DeleteWatch(&watch);
	net.DeleteSocket(&socket);
	eventloop.Delete(&loop);
}

Test(cframework/concurrency/eventloop, AnArenaClosesItsLoopAndSockets) {
	ArenaRef arena = memory.NewArena(Memory());
	EventLoopRef loop = eventloop.New(memory.ArenaAllocator(arena));
	SocketRef socket = nil;
	Check(net.NewSocket(memory.ArenaAllocator(arena), &socket, net.Udp, net.IPv4) == nil);
	Check(net.Bind(socket, net.LoopbackAddress(net.IPv4, 0)) == nil);
	Address address = LocalOf(socket);
	net.NewWatch(loop, socket, eventloop.ReadyToRead, Nothing, nil);
	eventloop.NewTimer(loop, chrono.Second, 0, Never, nil);
	memory.DeleteArena(&arena);  // the socket's cleanup deletes its watch, then the loop's closes the rest

	SocketRef again = nil;
	Check(net.NewSocket(Memory(), &again, net.Udp, net.IPv4) == nil);
	Check(net.Bind(again, address) == nil);  // the port is free
	net.DeleteSocket(&again);
}
