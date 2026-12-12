//
// eventloop: one loop per thread waits for everything it watches (timers, channels, signals, sockets) and calls the
// program's code, which never waits. Ctrl-C stops it early.
//
//		brick build && output/linux-amd64-debug/eventloop
//

#include <cframework/concurrency/channels>
#include <cframework/concurrency/eventloop>
#include <cframework/concurrency/threads>
#include <cframework/os>
#include <cframework/runtime>
#include <cframework/strings>

typedef struct {
	uint32 Number;
} Note;
DefineRef(Note);
DefineChannel(Note);

typedef struct {
	EventLoopRef loop;
	TimerRef ticker;
	ChannelWatchRef notes;
	SignalWatchRef interrupt;
	int32 ticks;
	int32 heard;
} Program;
DefineRef(Program);

// once the ticks and the notes are over, the signal watch goes too: with nothing left to watch, Run returns
static void FinishIfDone(ProgramRef program) {
	if (program->ticker == nil && program->notes == nil) {
		eventloop.DeleteSignalWatch(&program->interrupt);
	}
}

static void Tick(pointer context) {	 // every 100 ms, five times
	ProgramRef program = context;
	os.WriteStdout(strings.Format("tick {}\n", FormatInt(++program->ticks)));
	if (program->ticks == 5) {
		eventloop.DeleteTimer(&program->ticker);
		FinishIfDone(program);
	}
}

static void OnNote(pointer context, pointer message) {	// a message from another thread, on the loop's thread
	ProgramRef program = context;
	if (message == nil) {
		eventloop.DeleteChannelWatch(&program->notes);	// the channel is closed and empty
		FinishIfDone(program);
		return;
	}
	os.WriteStdout(strings.Format("note {} arrived\n", FormatUint(((NoteRef)message)->Number)));
	program->heard++;
}

static void OnInterrupt(pointer context, Signal signal) {
	(void)signal;
	ProgramRef program = context;
	os.WriteStdout(strings.Format("Ctrl-C: stopping\n"));
	eventloop.Stop(program->loop);
}

static error SendNotes(pointer context) {  // another thread, which never touches the loop itself
	ChannelRef channel = context;
	static Note notes[3] = {{1}, {2}, {3}};
	for (usize i = 0; i < 3; i++) {
		chrono.Sleep(120 * chrono.Millisecond);
		NoteRef note = &notes[i];
		NoteChannelSend(channel, &note);
	}
	channels.Close(channel);
	return nil;
}

error Main() {
	AllocatorRef allocator = runtime.Allocator();
	Program program = {.loop = eventloop.New(allocator)};
	ChannelRef channel = NoteChannelNew(allocator, 4);
	if (program.loop == nil || channel == nil) {
		return errors.OutOfMemory;
	}
	program.ticker = eventloop.NewTimer(program.loop, 100 * chrono.Millisecond, 100 * chrono.Millisecond, Tick, &program);
	program.notes = eventloop.NewChannelWatch(program.loop, channel, OnNote, &program);
	program.interrupt = eventloop.NewSignalWatch(program.loop, eventloop.SignalInterrupt, OnInterrupt, &program);
	ThreadRef sender = threads.New(allocator, SendNotes, channel, (ThreadOptions){});
	error err = sender != nil ? eventloop.Run(program.loop) : errors.OutOfMemory;  // until nothing is left to watch, or Stop
	os.WriteStdout(strings.Format("{} ticks, {} notes\n", FormatInt(program.ticks), FormatInt(program.heard)));
	eventloop.Delete(&program.loop);  // with the watches and timers it still has

	if (sender != nil) {
		error sent = threads.Wait(sender);
		threads.Delete(&sender);
		err = err != nil ? err : sent;
		// after a Ctrl-C, notes the loop never took are still in the channel, which must be empty when deleted
		NoteRef left = nil;
		while (NoteChannelReceive(channel, &left) == nil) {
		}
	}
	channels.Delete(&channel);
	return err;
}
