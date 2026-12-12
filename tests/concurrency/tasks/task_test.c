#include <cframework/testing>

#include <cframework/chrono>
#include <cframework/concurrency/channels>
#include <cframework/concurrency/eventloop>
#include <cframework/concurrency/tasks>
#include <cframework/concurrency/threads>
#include <cframework/concurrency/workers>
#include <cframework/memory>
#include <cframework/network/dns>
#include <cframework/network/net>

static EventLoopRef Loop(void) {
	EventLoopRef loop = eventloop.New(memory.System());
	Check(loop != nil);
	return loop;
}

// ~~~~ taking turns

typedef struct {
	char order[64];
	usize length;
} Turns;
DefineRef(Turns);

typedef struct {
	TurnsRef turns;
	char letter;
} Turn;
DefineRef(Turn);

static error TakeTurns(pointer context) {
	TurnRef turn = context;
	for (int32 i = 0; i < 3; i++) {
		turn->turns->order[turn->turns->length++] = turn->letter;
		tasks.Yield();
	}
	return nil;
}

Test(cframework/concurrency/tasks, TasksTakeTurnsAndTheLoopEndsWithThem) {
	EventLoopRef loop = Loop();
	Turns turns = {};
	Turn a = {&turns, 'a'};
	Turn b = {&turns, 'b'};
	TaskRef first = tasks.New(loop, TakeTurns, &a, (TaskOptions){.Name = NewStringOf("a")});
	TaskRef second = tasks.New(loop, TakeTurns, &b, (TaskOptions){});
	Check(first != nil && second != nil);
	Check(turns.length == 0);  // they start when the loop runs
	Check(eventloop.Run(loop) == nil);
	Check(turns.length == 6 && memcmp(turns.order, "ababab", 6) == 0);
	tasks.Delete(&first);
	tasks.Delete(&second);
	Check(first == nil);
	eventloop.Delete(&loop);
	tasks.Yield();	// nothing, outside a task
}

// ~~~~ waiting for another task, and sleeping

DefineError(errSlept, "slept");

static error SleepThenFail(pointer context) {
	(void)context;
	chrono.Sleep(20 * chrono.Millisecond);
	return errSlept;
}

typedef struct {
	EventLoopRef loop;
	error got;
	Duration waited;
	int32 counted;
} Waiting;
DefineRef(Waiting);

static error WaitForTheSleeper(pointer context) {
	WaitingRef waiting = context;
	Instant started = chrono.Now();
	TaskRef sleeper = tasks.New(waiting->loop, SleepThenFail, nil, (TaskOptions){});
	waiting->got = tasks.Wait(sleeper);
	waiting->waited = chrono.Since(started);
	tasks.Delete(&sleeper);
	return nil;
}

static error CountWhileOthersSleep(pointer context) {
	WaitingRef waiting = context;
	for (int32 i = 0; i < 5; i++) {
		waiting->counted++;
		chrono.Sleep(chrono.Millisecond);
	}
	return nil;
}

Test(cframework/concurrency/tasks, ATaskWaitsForAnotherWhileOthersRun) {
	EventLoopRef loop = Loop();
	Waiting waiting = {.loop = loop};
	TaskRef waiter = tasks.New(loop, WaitForTheSleeper, &waiting, (TaskOptions){});
	Check(tasks.Go(loop, CountWhileOthersSleep, &waiting, (TaskOptions){}) == nil);
	Check(eventloop.Run(loop) == nil);
	Check(waiting.got == errSlept);
	Check(waiting.waited >= 15 * chrono.Millisecond);
	Check(waiting.counted == 5);  // ran while the sleeper slept
	tasks.Delete(&waiter);
	eventloop.Delete(&loop);
}

// ~~~~ sockets: every call waits inside a task as it would on a plain thread, and only the task waits

typedef struct {
	SocketRef listener;
	Address at;
	char heard[32];
	usize heardLength;
	char answer[32];
	usize answerLength;
	error serverError;
	error clientError;
} Echo;
DefineRef(Echo);

static error EchoServer(pointer context) {
	EchoRef echo = context;
	SocketRef connection = nil;
	error err = net.Accept(echo->listener, memory.System(), &connection, nil);
	usize count = 0;
	err = err != nil ? err : net.Receive(connection, (byteArray){(byte*)echo->heard, sizeof(echo->heard)}, &count);
	echo->heardLength = count;
	err = err != nil ? err : net.SendString(connection, (string){echo->heard, count}, nil);
	if (connection != nil) {
		net.DeleteSocket(&connection);
	}
	echo->serverError = err;
	return err;
}

static error EchoClient(pointer context) {
	EchoRef echo = context;
	SocketRef socket = nil;
	error err = net.NewSocket(memory.System(), &socket, net.Tcp, net.IPv4);
	err = err != nil ? err : net.Connect(socket, echo->at);
	err = err != nil ? err : net.SendString(socket, NewStringOf("hello, task"), nil);
	usize count = 0;
	err = err != nil ? err : net.Receive(socket, (byteArray){(byte*)echo->answer, sizeof(echo->answer)}, &count);
	echo->answerLength = count;
	if (socket != nil) {
		net.DeleteSocket(&socket);
	}
	echo->clientError = err;
	return err;
}

Test(cframework/concurrency/tasks, ATcpEchoBetweenTwoTasksOfOneLoop) {
	EventLoopRef loop = Loop();
	Echo echo = {};
	Check(net.Listen(memory.System(), net.Tcp, NewStringOf("127.0.0.1:0"), (ListenOptions){}, &echo.listener) == nil);
	Check(net.LocalAddress(echo.listener, &echo.at) == nil);
	Check(tasks.Go(loop, EchoServer, &echo, (TaskOptions){.Name = NewStringOf("server")}) == nil);
	Check(tasks.Go(loop, EchoClient, &echo, (TaskOptions){.Name = NewStringOf("client")}) == nil);
	Check(eventloop.Run(loop) == nil);
	Check(echo.serverError == nil && echo.clientError == nil);
	Check(strings.Equal((string){echo.answer, echo.answerLength}, NewStringOf("hello, task")));
	net.DeleteSocket(&echo.listener);
	eventloop.Delete(&loop);
}

typedef struct {
	SocketRef socket;
	error got;
	Duration waited;
} Quiet;
DefineRef(Quiet);

static error ReceiveNothing(pointer context) {
	QuietRef quiet = context;
	byte buffer[16];
	usize count = 0;
	Instant started = chrono.Now();
	quiet->got = net.Receive(quiet->socket, NewArrayOf(byte, buffer), &count);
	quiet->waited = chrono.Since(started);
	return nil;
}

Test(cframework/concurrency/tasks, ASocketsTimeoutHoldsInATask) {
	EventLoopRef loop = Loop();
	Quiet quiet = {};
	Check(net.NewSocket(memory.System(), &quiet.socket, net.Udp, net.IPv4) == nil);
	Check(net.Bind(quiet.socket, net.LoopbackAddress(net.IPv4, 0)) == nil);
	net.SetTimeouts(quiet.socket, 30 * chrono.Millisecond, 0);
	Check(tasks.Go(loop, ReceiveNothing, &quiet, (TaskOptions){}) == nil);
	Check(eventloop.Run(loop) == nil);
	Check(quiet.got == errors.Timeout);
	Check(quiet.waited >= 25 * chrono.Millisecond);
	net.DeleteSocket(&quiet.socket);
	eventloop.Delete(&loop);
}

// ~~~~ channels, between tasks and threads

typedef struct {
	uint64 Number;
} Note;
DefineRef(Note);
DefineChannel(Note);

enum { noteCount = 50 };

typedef struct {
	ChannelRef channel;
	Note notes[noteCount];
	uint64 sum;
	int32 received;
} Notes;
DefineRef(Notes);

static error SendFromAThread(pointer context) {
	NotesRef notes = context;
	for (int32 i = 0; i < noteCount; i++) {
		NoteRef note = &notes->notes[i];
		note->Number = (uint64)i + 1;
		NoteChannelSend(notes->channel, &note);
	}
	channels.Close(notes->channel);
	return nil;
}

static error ReceiveInATask(pointer context) {
	NotesRef notes = context;
	NoteRef note = nil;
	while (NoteChannelReceive(notes->channel, &note) == nil) {
		notes->sum += note->Number;
		notes->received++;
	}
	return nil;
}

Test(cframework/concurrency/tasks, ATaskReceivesWhatAThreadSends) {
	EventLoopRef loop = Loop();
	Notes notes = {.channel = NoteChannelNew(memory.System(), 2)};	 // small: the thread waits for the task too
	Check(tasks.Go(loop, ReceiveInATask, &notes, (TaskOptions){}) == nil);
	ThreadRef sender = threads.New(memory.System(), SendFromAThread, &notes, (ThreadOptions){});
	Check(eventloop.Run(loop) == nil);
	Check(threads.Wait(sender) == nil);
	threads.Delete(&sender);
	Check(notes.received == noteCount && notes.sum == (uint64)noteCount * (noteCount + 1) / 2);
	channels.Delete(&notes.channel);
	eventloop.Delete(&loop);
}

static error SendFromATask(pointer context) {
	NotesRef notes = context;
	for (int32 i = 0; i < noteCount; i++) {
		NoteRef note = &notes->notes[i];
		note->Number = (uint64)i + 1;
		NoteChannelSend(notes->channel, &note);	 // waits while full: only this task waits
	}
	channels.Close(notes->channel);
	return nil;
}

Test(cframework/concurrency/tasks, TwoTasksTalkThroughAHandOver) {
	EventLoopRef loop = Loop();
	Notes notes = {.channel = NoteChannelNew(memory.System(), 0)};
	Check(tasks.Go(loop, ReceiveInATask, &notes, (TaskOptions){}) == nil);
	Check(tasks.Go(loop, SendFromATask, &notes, (TaskOptions){}) == nil);
	Check(eventloop.Run(loop) == nil);
	Check(notes.received == noteCount);
	channels.Delete(&notes.channel);
	eventloop.Delete(&loop);
}

// ~~~~ cancelling and deleting

typedef struct {
	ChannelRef channel;
	error first;
	error second;
	bool cleaned;
} Stuck;
DefineRef(Stuck);

static error WaitForever(pointer context) {
	StuckRef stuck = context;
	NoteRef note = nil;
	stuck->first = NoteChannelReceive(stuck->channel, &note);	 // nobody sends
	stuck->second = NoteChannelReceiveTimeout(stuck->channel, &note, chrono.Second);
	chrono.Sleep(chrono.Hour);	// cancelled: returns at once
	stuck->cleaned = true;
	return stuck->first;
}

typedef struct {
	TaskRef target;
	error got;
} Canceller;
DefineRef(Canceller);

static error CancelTheOther(pointer context) {
	CancellerRef canceller = context;
	chrono.Sleep(5 * chrono.Millisecond);
	tasks.Cancel(canceller->target);
	canceller->got = tasks.Wait(canceller->target);
	return nil;
}

Test(cframework/concurrency/tasks, ACancelledTaskEndsThroughItsErrorPaths) {
	EventLoopRef loop = Loop();
	Stuck stuck = {.channel = NoteChannelNew(memory.System(), 1)};
	Canceller canceller = {.target = tasks.New(loop, WaitForever, &stuck, (TaskOptions){})};
	Check(tasks.Go(loop, CancelTheOther, &canceller, (TaskOptions){}) == nil);
	Check(eventloop.Run(loop) == nil);
	Check(stuck.first == errors.Cancelled && stuck.second == errors.Cancelled && stuck.cleaned);
	Check(canceller.got == errors.Cancelled);
	tasks.Delete(&canceller.target);
	channels.Delete(&stuck.channel);	 // nobody waits on it any more
	eventloop.Delete(&loop);
}

Test(cframework/concurrency/tasks, ATaskThatNeverRanNeverRuns) {
	EventLoopRef loop = Loop();
	Stuck stuck = {.channel = NoteChannelNew(memory.System(), 1)};
	TaskRef waiting = tasks.New(loop, WaitForever, &stuck, (TaskOptions){});
	(void)waiting;
	eventloop.Delete(&loop);  // the loop never ran: the task is freed without running, though cancelled
	Check(!stuck.cleaned && stuck.first == nil);
	channels.Delete(&stuck.channel);
}

static void StopTheLoop(pointer context) { eventloop.Stop(context); }

static error DeleteTheWaiter(pointer context) {
	TaskRef* waiting = context;
	tasks.Yield();	// the other task is waiting by now
	tasks.Delete(waiting);
	return nil;
}

Test(cframework/concurrency/tasks, ADeletedTaskEndsAndFreesItself) {
	EventLoopRef loop = Loop();
	Stuck stuck = {.channel = NoteChannelNew(memory.System(), 1)};
	TaskRef waiting = tasks.New(loop, WaitForever, &stuck, (TaskOptions){});
	Check(tasks.Go(loop, DeleteTheWaiter, &waiting, (TaskOptions){}) == nil);
	Check(eventloop.Run(loop) == nil);	 // ends: the deleted task ended too
	Check(waiting == nil && stuck.cleaned);
	channels.Delete(&stuck.channel);
	eventloop.Delete(&loop);
}

Test(cframework/concurrency/tasks, DeletingALoopEndsItsTasksThroughTheirErrorPaths) {
	EventLoopRef loop = Loop();
	Stuck stuck = {.channel = NoteChannelNew(memory.System(), 1)};
	TaskRef waiting = tasks.New(loop, WaitForever, &stuck, (TaskOptions){});
	TimerRef stop = eventloop.NewTimer(loop, 10 * chrono.Millisecond, 0, StopTheLoop, loop);
	Check(eventloop.Run(loop) == nil);	// stopped while the task waits
	Check(!stuck.cleaned);
	(void)stop;
	(void)waiting;
	eventloop.Delete(&loop);  // the task is cancelled, ends, and is freed
	Check(stuck.cleaned && stuck.first == errors.Cancelled);
	channels.Delete(&stuck.channel);
}

Test(cframework/concurrency/tasks, AnArenaFreesItsLoopsTasksAsTheyAre) {
	ArenaRef arena = memory.NewArena(memory.System());
	EventLoopRef loop = eventloop.New(memory.ArenaAllocator(arena));
	Stuck stuck = {.channel = NoteChannelNew(memory.System(), 1)};	// not the arena's: it outlives the task
	TaskRef waiting = tasks.New(loop, WaitForever, &stuck, (TaskOptions){});
	TimerRef stop = eventloop.NewTimer(loop, 10 * chrono.Millisecond, 0, StopTheLoop, loop);
	Check(eventloop.Run(loop) == nil);
	(void)stop;
	(void)waiting;
	memory.DeleteArena(&arena);	 // the task is not run again: what it holds goes with the arena
	Check(!stuck.cleaned);
	channels.Delete(&stuck.channel);  // and it no longer waits on the channel, which would panic
}

// ~~~~ blocking work, and names

static void SlowSquare(pointer context) {
	uint64Ref number = context;
	chrono.Sleep(20 * chrono.Millisecond);
	*number *= *number;
}

typedef struct {
	WorkerPoolRef pool;
	uint64 number;
	error err;
	int32 counted;
	TaskRef self;
} Work;
DefineRef(Work);

static error SquareOnThePool(pointer context) {
	WorkRef work = context;
	work->err = workers.RunAndWait(work->pool, SlowSquare, &work->number);
	return nil;
}

static error CountMeanwhile(pointer context) {
	WorkRef work = context;
	for (int32 i = 0; i < 4; i++) {
		work->counted++;
		chrono.Sleep(chrono.Millisecond);
	}
	return nil;
}

Test(cframework/concurrency/tasks, BlockingWorkWaitsOnThePoolWhileOthersRun) {
	EventLoopRef loop = Loop();
	Work work = {.pool = workers.New(memory.System(), (WorkerPoolOptions){}), .number = 12};
	Check(tasks.Go(loop, SquareOnThePool, &work, (TaskOptions){}) == nil);
	Check(tasks.Go(loop, CountMeanwhile, &work, (TaskOptions){}) == nil);
	Check(eventloop.Run(loop) == nil);
	Check(work.err == nil && work.number == 144 && work.counted == 4);

	work.number = 5;	 // and from a plain thread, which blocks
	Check(workers.RunAndWait(work.pool, SlowSquare, &work.number) == nil && work.number == 25);
	workers.Delete(&work.pool);
	eventloop.Delete(&loop);
}

static error SquareThenBeCancelled(pointer context) {
	WorkRef work = context;
	tasks.Cancel(work->self);
	work->err = workers.RunAndWait(work->pool, SlowSquare, &work->number);  // a cancellation does not end this wait
	return nil;
}

Test(cframework/concurrency/tasks, ACancelledTaskStillWaitsForItsWork) {
	EventLoopRef loop = Loop();
	Work work = {.pool = workers.New(memory.System(), (WorkerPoolOptions){}), .number = 7};
	work.self = tasks.New(loop, SquareThenBeCancelled, &work, (TaskOptions){});
	Check(eventloop.Run(loop) == nil);
	Check(work.err == nil && work.number == 49);
	tasks.Delete(&work.self);
	workers.Delete(&work.pool);
	eventloop.Delete(&loop);
}

typedef struct {
	error err;
	usize count;
} Found;
DefineRef(Found);

static error LookUpLocalhost(pointer context) {
	FoundRef found = context;
	AddressList addresses = {};
	found->err = dns.Lookup(memory.System(), NewStringOf("localhost"), &addresses);	// the task waits; the loop goes on
	found->count = addresses.Length;
	AddressListDelete(&addresses);
	return nil;
}

Test(cframework/concurrency/tasks, ATaskLooksUpANameAsAPlainThreadDoes) {
	EventLoopRef loop = Loop();
	Found found = {};
	Check(tasks.Go(loop, LookUpLocalhost, &found, (TaskOptions){}) == nil);
	Check(eventloop.Run(loop) == nil);
	Check(found.err == nil && found.count >= 1);
	eventloop.Delete(&loop);
}

// ~~~~ loops on several threads, each with its own tasks

typedef struct {
	uint64 total;
} Tally;
DefineRef(Tally);

static error AddWithTurns(pointer context) {
	TallyRef tally = context;
	for (int32 i = 0; i < 100; i++) {
		tally->total++;	 // the tasks of one loop take turns: no lock
		if (i % 10 == 0) {
			tasks.Yield();
		}
	}
	return nil;
}

static error RunALoopOfTasks(pointer context) {
	TallyRef tally = context;
	EventLoopRef loop = eventloop.New(memory.System());
	for (int32 i = 0; i < 8; i++) {
		if (tasks.Go(loop, AddWithTurns, tally, (TaskOptions){.StackSize = 16 * 1024}) != nil) {
			return errors.OutOfMemory;
		}
	}
	error err = eventloop.Run(loop);
	eventloop.Delete(&loop);
	return err;
}

Test(cframework/concurrency/tasks, LoopsOnSeveralThreadsRunTheirOwnTasks) {
	enum { loops = 4 };
	Tally tallies[loops] = {};
	ThreadRef running[loops];
	for (int32 i = 0; i < loops; i++) {
		running[i] = threads.New(memory.System(), RunALoopOfTasks, &tallies[i], (ThreadOptions){});
	}
	for (int32 i = 0; i < loops; i++) {
		Check(threads.Wait(running[i]) == nil);
		threads.Delete(&running[i]);
		Check(tallies[i].total == 800);
	}
}

static void WaitOutsideATask(pointer context) {
	TaskRef task = context;
	CheckPanics("only another task can call it", (void)!tasks.Wait(task));
}

Test(cframework/concurrency/tasks, WaitingOutsideATaskIsAMistake) {
	EventLoopRef loop = Loop();
	Turns turns = {};
	Turn a = {&turns, 'a'};
	TaskRef task = tasks.New(loop, TakeTurns, &a, (TaskOptions){});
	TimerRef timer = eventloop.NewTimer(loop, 0, 0, WaitOutsideATask, task);
	Check(eventloop.Run(loop) == nil);
	eventloop.DeleteTimer(&timer);
	tasks.Delete(&task);
	eventloop.Delete(&loop);
}
