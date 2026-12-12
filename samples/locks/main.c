//
// locks: a Mutex around shared state; Guarded data, reachable only under its lock; a Condition to wait for
// another thread; and code that runs Once, however many threads call it.
//
//		brick build && output/linux-amd64-debug/locks
//

#include <cframework/concurrency/locks>
#include <cframework/concurrency/threads>
#include <cframework/os>
#include <cframework/runtime>
#include <cframework/strings>

typedef struct {
	uint64 sent;
	uint64 received;
} Stats;
DefineRef(Stats);

typedef struct {
	MutexRef mutex;
	ConditionRef finished;	 // a worker is done
	int32 done;				 // under the mutex
	GuardedRef stats;		 // Stats, reachable only while its lock is held
} Shared;
DefineRef(Shared);

static Once configured;
static int32 configurations;

static error Configure(void) {
	configurations++;  // runs once, whoever calls RunOnce first; the others wait for it
	return nil;
}

static error Work(pointer context) {
	SharedRef shared = context;
	error err = locks.RunOnce(&configured, Configure);
	for (int32 i = 0; err == nil && i < 1000; i++) {
		StatsRef stats = locks.LockGuarded(shared->stats);
		stats->sent += 2;
		stats->received += 1;
		locks.UnlockGuarded(shared->stats, &stats);	 // stats is nil from here on: a late use fails at once
	}
	locks.Lock(shared->mutex);
	shared->done++;
	locks.Signal(shared->finished);
	locks.Unlock(shared->mutex);
	return err;
}

error Main() {
	AllocatorRef allocator = runtime.Allocator();
	enum { workers = 4 };
	Shared shared = {
		.mutex = locks.NewMutex(allocator),
		.finished = locks.NewCondition(allocator),
		.stats = locks.NewGuarded(allocator, sizeof(Stats)),
	};
	if (shared.mutex == nil || shared.finished == nil || shared.stats == nil) {
		return errors.OutOfMemory;
	}
	ThreadRef running[workers];
	for (int32 i = 0; i < workers; i++) {
		running[i] = threads.New(allocator, Work, &shared, (ThreadOptions){});
	}

	// waiting for a condition: always in a loop that checks the real state
	locks.Lock(shared.mutex);
	while (shared.done < workers) {
		locks.Wait(shared.finished, shared.mutex);
	}
	locks.Unlock(shared.mutex);

	error err = nil;
	for (int32 i = 0; i < workers; i++) {
		error ended = running[i] != nil ? threads.Wait(running[i]) : errors.OutOfMemory;
		err = err != nil ? err : ended;
		threads.Delete(&running[i]);
	}
	StatsRef stats = locks.LockGuarded(shared.stats);
	os.WriteStdout(strings.Format("{} workers: {} sent, {} received; configured {} time\n", FormatInt(workers), FormatUint(stats->sent),
				  FormatUint(stats->received), FormatInt(configurations)));
	locks.UnlockGuarded(shared.stats, &stats);
	locks.DeleteGuarded(&shared.stats);
	locks.DeleteCondition(&shared.finished);
	locks.DeleteMutex(&shared.mutex);
	return err;
}
