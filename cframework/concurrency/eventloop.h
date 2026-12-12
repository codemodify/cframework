#ifndef cframework_concurrency_eventloop_h
#define cframework_concurrency_eventloop_h

//
// cframework/concurrency/eventloop: one loop per thread. It waits for whatever it watches (sockets, timers,
// channels, signals) and calls the program's code, which never waits.
// design.md section 12 ("EventLoop"); under-the-hood.md section 5.
//
//		EventLoopRef loop = eventloop.New(allocator);
//		TimerRef keepalive = eventloop.NewTimer(loop, 0, 30 * chrono.Second, SendKeepalive, service);	 // now, then every 30 s
//		SignalWatchRef stop = eventloop.NewSignalWatch(loop, eventloop.SignalTerminate, Shutdown, loop);	 // which calls EventLoopStop
//		SocketWatchRef relay = net.NewWatch(loop, socket, eventloop.ReadyToRead, OnPacket, service);  // the net block's
//		ChannelWatchRef done = eventloop.NewChannelWatch(loop, finished, OnLookup, service);	 // a worker pool's results
//		error err = eventloop.Run(loop);	 // until EventLoopStop, or nothing is left to watch
//		eventloop.Delete(&loop);			 // with every watch and timer it still has
//
// A loop and its watches are used only from the thread that runs the loop; other threads reach it through
// EventLoopStop and channels. While a loop runs, waiting calls on its thread do not wait: a socket returns
// net.ErrWouldBlock, and its watch says when to try again. In Debug a callback that runs longer than 100 ms is reported
// on standard error. A watch may be deleted inside any callback, its own included.
//

#include <cframework/chrono>
#include <cframework/concurrency/channels>
#include <cframework/memory>
#include <cframework/types>

typedef struct EventLoop EventLoop;
DefineRef(EventLoop);

// nil: out of memory or OS resources
EventLoopRef cframework_eventloop_New(AllocatorRef allocator);

// not while it runs; deletes the watches and timers it still has, so references to them are no longer valid
void cframework_eventloop_Delete(EventLoopRefRef loop);

// runs callbacks until EventLoopStop, or until nothing is left to watch; one loop at a time per thread
[[nodiscard]] error cframework_eventloop_Run(EventLoopRef loop);

// from any thread, or a callback: Run returns once the callback running now (if any) has
void cframework_eventloop_Stop(EventLoopRef loop);

// ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~
// Timers, on the monotonic clock

typedef void (*TimerCode)(pointer context);

typedef struct Timer Timer;
DefineRef(Timer);

// runs `code` once `after` has passed, then every `every` (0: once). A timer that runs late runs once; it does not
// catch up. A timer that has run once stays until deleted, and TimerChange can start it again. nil: out of memory.
TimerRef cframework_eventloop_NewTimer(EventLoopRef loop, Duration after, Duration every, TimerCode code, pointer context);

// starts it again from now: a keepalive pushed back by traffic
void cframework_eventloop_ResetTimer(TimerRef timer, Duration after, Duration every);

void cframework_eventloop_DeleteTimer(TimerRefRef timer);  // usable with Deferred

// ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~
// Channels: messages from other threads

// one message, handed over to the code; nil once, after the channel is closed and every message is taken
typedef void (*ChannelCode)(pointer context, pointer message);

typedef struct ChannelWatch ChannelWatch;
DefineRef(ChannelWatch);

// takes the channel's messages as they arrive and hands each to `code`. One watch per channel; the channel outlives
// its watch. A hand-over channel (capacity 0) works too, but only sends that wait. nil: out of memory.
ChannelWatchRef cframework_eventloop_NewChannelWatch(EventLoopRef loop, ChannelRef channel, ChannelCode code, pointer context);
void cframework_eventloop_DeleteChannelWatch(ChannelWatchRefRef watch);

// ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~
// Signals

typedef enum : uint8 {
	cframework_eventloop_SignalTerminate, // SIGTERM; on Windows: the console closed, the user logging off, the machine shutting down
	cframework_eventloop_SignalInterrupt, // SIGINT; on Windows: Ctrl-C and Ctrl-Break
	cframework_eventloop_SignalHangUp,	  // SIGHUP (reread the configuration, by custom); never on Windows
} Signal;

typedef void (*SignalCode)(pointer context, Signal signal);

typedef struct SignalWatch SignalWatch;
DefineRef(SignalWatch);

// While a signal has a watch it no longer does what it did before (end the process); after the last watch goes it
// does again. The callback runs on the loop, never in a signal handler. One loop in the process watches signals at
// a time: a watch on a second loop panics. On Windows, the system ends the process soon after the console closes
// (about 5 seconds; 20 at shutdown), so a eventloop.SignalTerminate there must be handled quickly. nil: out of memory.
SignalWatchRef cframework_eventloop_NewSignalWatch(EventLoopRef loop, Signal signal, SignalCode code, pointer context);
void cframework_eventloop_DeleteSignalWatch(SignalWatchRefRef watch);

// ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~
// Readiness: what sockets (net.NewWatch) and later pipes are watched for. Level-triggered: a
// watch is told again while it stays ready, so a callback that takes only part of what is there loses nothing.

typedef enum : uint8 {
	cframework_eventloop_ReadyToRead = 1,  // or to accept; also when the other side closed (reading gives 0) or the socket failed
	cframework_eventloop_ReadyToWrite = 2, // or a connection has finished, one way or the other; also when the socket failed
} Readiness;

// what is ready, of what was wanted: one of the two, or both
typedef void (*ReadyCode)(pointer context, Readiness ready);

// For blocks whose objects the loop watches by their OS handle (descriptor or SOCKET); programs use those blocks'
// own watches. `owner` is the object's own reference to its watch: set here, and set to nil when the watch goes,
// whichever way it goes (deleted, or with its loop).
typedef struct ReadyWatch ReadyWatch;
DefineRef(ReadyWatch);

ReadyWatchRef cframeworkNewReadyWatch(EventLoopRef loop, uintptr handle, Readiness wanted, ReadyCode code, pointer context,
								   ReadyWatchRefRef owner);
void cframeworkReadyWatchChange(ReadyWatchRef watch, Readiness wanted);  // 0: nothing for now
void cframeworkDeleteReadyWatch(ReadyWatchRefRef watch);

// true while this thread is running a loop's callbacks: calls that would wait return net.ErrWouldBlock instead
bool cframeworkInsideEventLoop(void);

// the allocator the loop came from, for blocks whose objects belong to a loop and must go before it (DNS lookups)
AllocatorRef cframeworkEventLoopAllocator(EventLoopRef loop);

// For the task block: its part of each round of a loop that has tasks. Set when the loop's first task starts.
typedef struct {
	void (*run)(pointer state);		 // runs the tasks that can run, each until it waits or ends
	bool (*canRun)(pointer state);	 // a task can run now: the loop does not wait
	bool (*alive)(pointer state);	 // a task has not ended: the loop goes on
	void (*end)(pointer state, bool unwind);  // the loop is closing: cancels its tasks and lets them end (eventloop.Delete),
											  // or frees them without running them again (an arena's cleanup)
} cframeworkLoopTasks;

void cframeworkEventLoopSetTasks(EventLoopRef loop, cframeworkLoopTasks const* tasks, pointer state);
pointer cframeworkEventLoopTaskState(EventLoopRef loop);  // nil before the loop's first task
void cframeworkEventLoopWake(EventLoopRef loop);			 // from any thread: the loop's next round begins at once

// ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~
// The package: cframework_eventloop_<Name> above is called or read as eventloop.<Name>. The table is constant, so an
// optimised build calls the functions directly and folds the constants.

typedef struct {
	typeof(cframework_eventloop_New)* New;
	typeof(cframework_eventloop_Delete)* Delete;
	typeof(cframework_eventloop_Run)* Run cframeworkMustUse;
	typeof(cframework_eventloop_Stop)* Stop;
	typeof(cframework_eventloop_NewTimer)* NewTimer;
	typeof(cframework_eventloop_ResetTimer)* ResetTimer;
	typeof(cframework_eventloop_DeleteTimer)* DeleteTimer;
	typeof(cframework_eventloop_NewChannelWatch)* NewChannelWatch;
	typeof(cframework_eventloop_DeleteChannelWatch)* DeleteChannelWatch;
	typeof(cframework_eventloop_NewSignalWatch)* NewSignalWatch;
	typeof(cframework_eventloop_DeleteSignalWatch)* DeleteSignalWatch;
	Signal SignalTerminate;
	Signal SignalInterrupt;
	Signal SignalHangUp;
	Readiness ReadyToRead;
	Readiness ReadyToWrite;
} cframeworkEventloopPackage;

[[maybe_unused]] static cframeworkEventloopPackage const eventloop = {
	.New = cframework_eventloop_New,
	.Delete = cframework_eventloop_Delete,
	.Run = cframework_eventloop_Run,
	.Stop = cframework_eventloop_Stop,
	.NewTimer = cframework_eventloop_NewTimer,
	.ResetTimer = cframework_eventloop_ResetTimer,
	.DeleteTimer = cframework_eventloop_DeleteTimer,
	.NewChannelWatch = cframework_eventloop_NewChannelWatch,
	.DeleteChannelWatch = cframework_eventloop_DeleteChannelWatch,
	.NewSignalWatch = cframework_eventloop_NewSignalWatch,
	.DeleteSignalWatch = cframework_eventloop_DeleteSignalWatch,
	.SignalTerminate = cframework_eventloop_SignalTerminate,
	.SignalInterrupt = cframework_eventloop_SignalInterrupt,
	.SignalHangUp = cframework_eventloop_SignalHangUp,
	.ReadyToRead = cframework_eventloop_ReadyToRead,
	.ReadyToWrite = cframework_eventloop_ReadyToWrite,
};

#endif
