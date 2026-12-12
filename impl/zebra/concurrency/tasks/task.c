#include <cframework/concurrency/tasks>

#include <cframework/chrono>
#include <cframework/concurrency/atomic>
#include <cframework/concurrency/locks>

#include "context.h"

#include <stdio.h>	// Debug's reports

// Each loop that has tasks has one TaskLoop: a queue of tasks that can run, and a list of tasks other threads woke.
// The loop runs the queue once per round (eventloop.c calls loopRun); a task runs until it waits (park) or ends, then
// switches back to the loop's own context. Waiting is one thing for every block: park, until a wake, a timeout or
// cancellation. A wake may come from any thread, before the park as well as during it: `signal` remembers it, and
// `listed` keeps a task from being put on the woken list twice.

enum {
	defaultStack = 64 * 1024,
	smallestStack = 16 * 1024,
	nameRoom = 32,
};

enum : uint8 { taskReady, taskRunning, taskWaiting, taskEnded };

typedef struct TaskLoop TaskLoop;

struct Task {
	TaskLoop* home;
	TaskCode code;
	pointer context;
	char name[nameRoom];
	usize nameLength;
	cframeworkContext stack;
	uint8 state;
	bool cancelled;	 // sticky: every wait returns errors.Cancelled from now on
	bool detached;	 // nobody holds it: it frees itself when it ends
	bool reported;	 // tasks.Go's: in Debug, its error is reported
	bool started;	 // has run; one cancelled before it ever ran never does
	bool timedOut;
	error result;
	TaskRef waiter;	   // a task inside tasks.Wait for this one
	TimerRef timer;	   // a park's timeout
	ReadyWatchRef watch;  // waitReady's
	void (*leave)(pointer argument);  // takes the waiting task off another block's list, should it be freed meanwhile
	pointer leaveArgument;
	AtomicBool signal;	  // a wake came; the next park returns at once
	AtomicBool listed;	  // on the woken list
	TaskRef next;		  // in the ready queue: the loop thread's alone
	TaskRef nextWoken;	  // on the woken list: under its lock, from any thread; a task can be on both at once
	TaskRef nextAll;	  // every task of the loop, for ending them
	TaskRef previousAll;
};

struct TaskLoop {
	EventLoopRef loop;
	AllocatorRef allocator;
	cframeworkContext scheduler;  // the loop thread's own context
	bool schedulerKnown;
	TaskRef first;	// the ready queue
	TaskRef last;
	TaskRef all;
	usize alive;	   // tasks that have not ended
	MutexRef wokenLock;  // the system allocator's: an arena would close it before the loop
	TaskRef woken;	   // woken from any thread; the loop moves them to the queue
	AtomicBool hasWoken;
};

static __thread TaskRef currentTask;  // the task running on this thread, or nil

[[maybe_unused]] static string taskName(TaskRefMC task) {  // for Debug's reports
	return task->nameLength > 0 ? (string){task->name, task->nameLength} : NewStringOf("a task");
}

// ~~~~ the queue

static void makeReady(TaskRef task) {
	TaskLoop* home = task->home;
	task->state = taskReady;
	task->next = nil;
	if (home->last != nil) {
		home->last->next = task;
	} else {
		home->first = task;
	}
	home->last = task;
}

// the woken list into the queue: those still waiting become ready
static void takeWoken(TaskLoop* home) {
	if (!atomic.SwapBool(&home->hasWoken, false)) {
		return;
	}
	locks.Lock(home->wokenLock);
	TaskRef woken = home->woken;
	home->woken = nil;
	TaskRef taken[64];	 // read under the lock: once `listed` is cleared, another thread may list a task again
	usize count = 0;
	bool more = false;
	for (TaskRef task = woken; task != nil; task = task->nextWoken) {
		if (count == 64) {
			home->woken = task;	 // the rest stay listed, for the next round
			more = true;
			break;
		}
		taken[count++] = task;
	}
	for (usize i = 0; i < count; i++) {
		atomic.StoreBool(&taken[i]->listed, false);
	}
	locks.Unlock(home->wokenLock);
	if (more) {
		atomic.StoreBool(&home->hasWoken, true);
	}
	for (usize i = 0; i < count; i++) {
		if (taken[i]->state == taskWaiting) {
			makeReady(taken[i]);
		}
	}
}

// from any thread
static void wake(pointer object) {
	TaskRef task = object;
	TaskLoop* home = task->home;
	atomic.StoreBool(&task->signal, true);
	if (!atomic.SwapBool(&task->listed, true)) {
		locks.Lock(home->wokenLock);
		task->nextWoken = home->woken;
		home->woken = task;
		locks.Unlock(home->wokenLock);
		atomic.StoreBool(&home->hasWoken, true);
	}
	cframeworkEventLoopWake(home->loop);
}

// ~~~~ running

static void freeTask(TaskRef task) {
	TaskLoop* home = task->home;
	if (atomic.LoadBool(&task->listed)) {  // woken after its last wait: off the list, which another thread may read
		locks.Lock(home->wokenLock);
		for (TaskRef* link = &home->woken; *link != nil; link = &(*link)->nextWoken) {
			if (*link == task) {
				*link = task->nextWoken;
				break;
			}
		}
		locks.Unlock(home->wokenLock);
	}
	if (task->previousAll != nil) {
		task->previousAll->nextAll = task->nextAll;
	} else {
		home->all = task->nextAll;
	}
	if (task->nextAll != nil) {
		task->nextAll->previousAll = task->previousAll;
	}
	cframeworkContextDelete(&task->stack);
	DeleteValue(home->allocator, &task);
}

// on the loop's own stack, once the task has switched back for the last time
static void finish(TaskRef task) {
	TaskLoop* home = task->home;
	home->alive--;
#if defined(cframework_mode_debug)
	usize used = cframeworkContextUsed(&task->stack);
	if (used > task->stack.size / 4 * 3) {
		fprintf(stderr, "cframework: %.*s used %zu KB of its %zu KB stack; give it a larger TaskOptions.StackSize\n",
				(int)taskName(task).Length, taskName(task).Data, used / 1024, task->stack.size / 1024);
	}
	if (task->reported && task->result != nil && task->result != errors.Cancelled) {
		fprintf(stderr, "cframework: %.*s ended with an error nobody waited for: %.*s\n", (int)taskName(task).Length,
				taskName(task).Data, (int)task->result->Text.Length, task->result->Text.Data);
	}
#endif
	cframeworkContextDelete(&task->stack);	 // the stack is not needed any more; the record is, until it is deleted
	if (task->waiter != nil) {
		wake(task->waiter);
	}
	if (task->detached) {
		freeTask(task);
	}
}

static void resume(TaskRef task) {
	TaskLoop* home = task->home;
	if (task->cancelled && !task->started) {
		task->state = taskEnded;  // cancelled before its code ever ran: it never runs
		task->result = errors.Cancelled;
		finish(task);
		return;
	}
	task->started = true;
	task->state = taskRunning;
	currentTask = task;
#if defined(cframework_mode_debug)
	Instant started = chrono.Now();
#endif
	cframeworkContextSwitch(&home->scheduler, &task->stack, false);
	currentTask = nil;
#if defined(cframework_mode_debug)
	Duration held = chrono.Since(started);
	if (held > 100 * chrono.Millisecond) {
		fprintf(stderr, "cframework: %.*s kept its loop's thread for %lld ms without waiting\n", (int)taskName(task).Length,
				taskName(task).Data, (long long)(held / chrono.Millisecond));
	}
#endif
	if (task->state == taskEnded) {
		finish(task);
	}
}

static void knowScheduler(TaskLoop* home) {
	if (!home->schedulerKnown) {
		cframeworkContextOfThread(&home->scheduler);  // on the thread that runs the loop
		home->schedulerKnown = true;
	}
}

// what was ready when the round began; tasks that become ready meanwhile wait for the next round, so one task that
// yields again and again cannot hold the loop
static void runOnce(TaskLoop* home) {
	knowScheduler(home);
	takeWoken(home);
	TaskRef batch = home->first;
	home->first = home->last = nil;
	while (batch != nil) {
		TaskRef task = batch;
		batch = task->next;
		task->next = nil;
		resume(task);
	}
}

// a new task's first code, on its own stack
static void taskEntry(pointer argument) {
	TaskRef task = argument;
	cframeworkContextStarted(&task->home->scheduler);
	task->result = task->code(task->context);
	task->state = taskEnded;
	cframeworkContextSwitch(&task->stack, &task->home->scheduler, true);
	Panic("an ended task was resumed");
}

// ~~~~ waiting: the hooks the other blocks reach through memory.h

static void onTimeout(pointer context) {
	TaskRef task = context;
	task->timedOut = true;
	wake(task);
}

static error park(Duration timeout, bool forever) {
	TaskRef task = currentTask;
	Ensure(task != nil);
	if (task->cancelled) {
		return errors.Cancelled;
	}
	if (atomic.SwapBool(&task->signal, false)) {
		return nil;	 // woken before it got here
	}
	task->timedOut = false;
	if (!forever) {
		if (timeout <= 0) {
			return errors.Timeout;
		}
		task->timer = eventloop.NewTimer(task->home->loop, timeout, 0, onTimeout, task);
		if (task->timer == nil) {
			return errors.OutOfMemory;
		}
	}
	task->state = taskWaiting;
	cframeworkContextSwitch(&task->stack, &task->home->scheduler, false);
	eventloop.DeleteTimer(&task->timer);
	atomic.StoreBool(&task->signal, false);
	return task->cancelled ? errors.Cancelled : task->timedOut ? errors.Timeout : nil;
}

static void parkThrough(void) {
	TaskRef task = currentTask;
	Ensure(task != nil);
	if (atomic.SwapBool(&task->signal, false)) {
		return;
	}
	task->state = taskWaiting;
	cframeworkContextSwitch(&task->stack, &task->home->scheduler, false);
	atomic.StoreBool(&task->signal, false);
}

static void onReady(pointer context, Readiness ready) {
	(void)ready;
	wake(context);
}

static error waitReady(uintptr handle, uint8 wanted, Duration timeout, bool forever) {
	TaskRef task = currentTask;
	Ensure(task != nil);
	if (task->cancelled) {
		return errors.Cancelled;
	}
	if (cframeworkNewReadyWatch(task->home->loop, handle, (Readiness)wanted, onReady, task, &task->watch) == nil) {
		return errors.OutOfMemory;
	}
	error err = park(timeout, forever);
	cframeworkDeleteReadyWatch(&task->watch);
	return err;
}

static pointer current(void) { return currentTask; }

static pointer loopOf(pointer task) { return ((TaskRef)task)->home->loop; }

static void leaving(void (*leave)(pointer), pointer argument) {
	TaskRef task = currentTask;
	Ensure(task != nil);
	task->leave = leave;
	task->leaveArgument = argument;
}

static cframeworkTaskHooks const hooks = {current, park, wake, parkThrough, waitReady, loopOf, leaving};

// ~~~~ the loop's part (eventloop.c)

static void loopRun(pointer state) { runOnce(state); }

static bool loopCanRun(pointer state) {
	TaskLoop* home = state;
	return home->first != nil || atomic.LoadBool(&home->hasWoken);
}

static bool loopAlive(pointer state) { return ((TaskLoop*)state)->alive > 0; }

// `unwind`: cancels every task and runs them until they have ended; otherwise takes the waiting ones off other blocks'
// lists. Then frees them all.
static void loopEnd(pointer state, bool unwind) {
	TaskLoop* home = state;
	knowScheduler(home);
	for (TaskRef task = home->all; task != nil; task = task->nextAll) {
		task->cancelled = true;
		if (unwind && task->state == taskWaiting) {
			makeReady(task);
		} else if (!unwind && task->leave != nil) {
			task->leave(task->leaveArgument);
		}
	}
	while (unwind && home->alive > 0) {
		takeWoken(home);
		if (home->first == nil) {
			chrono.Sleep(chrono.Millisecond);  // a task waits for work it handed to another thread, which cannot be stopped
			continue;
		}
		runOnce(home);
	}
	while (home->all != nil) {
		freeTask(home->all);
	}
	locks.DeleteMutex(&home->wokenLock);
	AllocatorRef allocator = home->allocator;
	DeleteValue(allocator, &home);
}

static cframeworkLoopTasks const loopTasks = {loopRun, loopCanRun, loopAlive, loopEnd};

static TaskLoop* homeOf(EventLoopRef loop) {
	TaskLoop* home = cframeworkEventLoopTaskState(loop);
	if (home != nil) {
		return home;
	}
	AllocatorRef allocator = cframeworkEventLoopAllocator(loop);
	home = NewValue(allocator, TaskLoop);
	if (home == nil) {
		return nil;
	}
	home->loop = loop;
	home->allocator = allocator;
	home->wokenLock = locks.NewMutex(memory.System());
	if (home->wokenLock == nil) {
		DeleteValue(allocator, &home);
		return nil;
	}
	cframeworkInstallTaskHooks(&hooks);
	cframeworkEventLoopSetTasks(loop, &loopTasks, home);
	return home;
}

// ~~~~ the package

static TaskRef newTask(EventLoopRef loop, TaskCode code, pointer context, TaskOptions options) {
	Ensure(loop != nil && code != nil);
	TaskLoop* home = homeOf(loop);
	if (home == nil) {
		return nil;
	}
	TaskRef task = NewValue(home->allocator, Task);
	if (task == nil) {
		return nil;
	}
	usize size = options.StackSize == 0 ? defaultStack : options.StackSize < smallestStack ? smallestStack : options.StackSize;
	if (cframeworkContextNew(&task->stack, size, taskEntry, task) != nil) {
		DeleteValue(home->allocator, &task);
		return nil;
	}
	task->home = home;
	task->code = code;
	task->context = context;
	task->nameLength = options.Name.Length < nameRoom ? options.Name.Length : nameRoom;
	if (task->nameLength > 0) {
		memcpy(task->name, options.Name.Data, task->nameLength);
	}
	task->nextAll = home->all;
	if (home->all != nil) {
		home->all->previousAll = task;
	}
	home->all = task;
	home->alive++;
	makeReady(task);
	return task;
}

TaskRef cframework_tasks_New(EventLoopRef loop, TaskCode code, pointer context, TaskOptions options) {
	return newTask(loop, code, context, options);
}

error cframework_tasks_Go(EventLoopRef loop, TaskCode code, pointer context, TaskOptions options) {
	TaskRef task = newTask(loop, code, context, options);
	if (task == nil) {
		return errors.OutOfMemory;
	}
	task->detached = true;
	task->reported = true;
	return nil;
}

error cframework_tasks_Wait(TaskRef task) {
	Ensure(task != nil);
	TaskRef self = currentTask;
	if (self == nil) {
		Panic("tasks.Wait waits: only another task can call it");
	}
	Ensure(task != self && task->home == self->home);
	while (task->state != taskEnded) {
		Ensure(task->waiter == nil || task->waiter == self);  // one task waits for another
		task->waiter = self;
		error err = park(0, true);
		task->waiter = nil;
		if (err != nil) {
			return err;
		}
	}
	return task->result;
}

void cframework_tasks_Cancel(TaskRef task) {
	Ensure(task != nil);
	if (task->state == taskEnded || task->cancelled) {
		return;
	}
	task->cancelled = true;
	if (task->state == taskWaiting) {
		wake(task);
	}
}

void cframework_tasks_Delete(TaskRefRef reference) {
	Ensure(reference != nil);
	TaskRef task = *reference;
	if (task == nil) {
		return;
	}
	*reference = nil;
	if (task->state == taskEnded) {
		freeTask(task);
		return;
	}
	task->detached = true;
	cframework_tasks_Cancel(task);
}

void cframework_tasks_Yield(void) {
	TaskRef task = currentTask;
	if (task == nil) {
		return;
	}
	makeReady(task);
	cframeworkContextSwitch(&task->stack, &task->home->scheduler, false);
}
