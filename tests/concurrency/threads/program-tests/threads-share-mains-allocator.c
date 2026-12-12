// expect exit: 0
// expect stderr (debug): leak: 8 bytes allocated at
// expect stderr (debug): threads-share-mains-allocator.c:29 in Work
#include <cframework/concurrency/threads>
#include <cframework/runtime>

DefineArrayFunctions(uint32);

enum { workers = 8, rounds = 5000 };

typedef struct {
	AllocatorRef allocator;
	bool forget;
} Job;
DefineRef(Job);

// every thread allocates from the program's allocator, which in Debug is one memory check for all of them; one worker
// forgets a value, which the report at exit names
static error Work(pointer context) {
	JobRef job = context;
	for (int32 i = 0; i < rounds; i++) {
		uint32Array ports = uint32ArrayNew(job->allocator, (usize)(i % 13) + 1);
		if (ports.Length == 0) {
			return errors.OutOfMemory;
		}
		uint32ArrayDelete(job->allocator, &ports);
	}
	if (job->forget) {
		uint64Ref forgotten = NewValue(job->allocator, uint64);
		(void)forgotten;
	}
	return nil;
}

error Main() {
	AllocatorRef allocator = runtime.Allocator();
	Job jobs[workers];
	ThreadRef running[workers];
	error err = nil;
	for (int32 i = 0; i < workers; i++) {
		jobs[i] = (Job){allocator, i == workers - 1};
		running[i] = threads.New(allocator, Work, &jobs[i], (ThreadOptions){});
		if (running[i] == nil) {
			err = errors.OutOfMemory;
		}
	}
	for (int32 i = 0; i < workers; i++) {
		if (running[i] != nil) {
			error result = threads.Wait(running[i]);
			err = err != nil ? err : result;
			threads.Delete(&running[i]);
		}
	}
	return err;
}
