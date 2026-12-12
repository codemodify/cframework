//
// atomic: counters and flags several threads touch without a lock, one function per type, as in Go.
//
//		brick build && output/linux-amd64-debug/atomic
//

#include <cframework/chrono>
#include <cframework/concurrency/atomic>
#include <cframework/concurrency/threads>
#include <cframework/os>
#include <cframework/runtime>
#include <cframework/strings>

typedef struct {
	AtomicUint64 requests;	// a plain += does not compile: only atomic.AddUint64 changes it
	AtomicBool stopping;
	AtomicInt32 winner;		// 0 until the first worker claims it
} Server;
DefineRef(Server);

typedef struct {
	ServerRef server;
	int32 number;
} Worker;
DefineRef(Worker);

static error Serve(pointer context) {
	WorkerRef worker = context;
	(void)atomic.CompareAndSwapInt32(&worker->server->winner, 0, worker->number);	 // only the first succeeds
	while (!atomic.LoadBool(&worker->server->stopping)) {
		atomic.AddUint64(&worker->server->requests, 1);
		chrono.Sleep(chrono.Millisecond);
	}
	return nil;
}

error Main() {
	AllocatorRef allocator = runtime.Allocator();
	enum { count = 4 };
	Server server = {};
	Worker workers[count];
	ThreadRef running[count];
	for (int32 i = 0; i < count; i++) {
		workers[i] = (Worker){&server, i + 1};
		running[i] = threads.New(allocator, Serve, &workers[i], (ThreadOptions){});
	}
	chrono.Sleep(50 * chrono.Millisecond);
	atomic.StoreBool(&server.stopping, true);  // the workers see it on their next turn
	error err = nil;
	for (int32 i = 0; i < count; i++) {
		error ended = running[i] != nil ? threads.Wait(running[i]) : errors.OutOfMemory;
		err = err != nil ? err : ended;
		threads.Delete(&running[i]);
	}
	os.WriteStdout(strings.Format("{} workers served {} requests in 50 ms; worker {} started first\n", FormatInt(count),
				  FormatUint(atomic.LoadUint64(&server.requests)), FormatInt(atomic.LoadInt32(&server.winner))));
	return err;
}
