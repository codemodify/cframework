#include <cframework/testing>

#include <cframework/concurrency/atomic>
#include <cframework/concurrency/threads>
#include <cframework/memory>

enum { workers = 4, rounds = 100000 };

typedef struct {
	AtomicUint64 total;
	AtomicInt32 swapped;  // counted with compare-and-swap instead of add
	AtomicBool started;
} Counters;
DefineRef(Counters);

static error Count(pointer context) {
	CountersRef counters = context;
	atomic.StoreBool(&counters->started, true);
	for (int32 i = 0; i < rounds; i++) {
		atomic.AddUint64(&counters->total, 1);
		int32 seen = atomic.LoadInt32(&counters->swapped);
		while (!atomic.CompareAndSwapInt32(&counters->swapped, seen, seen + 1)) {
			seen = atomic.LoadInt32(&counters->swapped);
		}
	}
	return nil;
}

Test(cframework/concurrency/atomic, AtomicsStartAtZero) {
	Counters counters = {};
	Check(atomic.LoadUint64(&counters.total) == 0);
	Check(atomic.LoadInt32(&counters.swapped) == 0);
	Check(atomic.LoadBool(&counters.started) == false);
}

Test(cframework/concurrency/atomic, AddReturnsTheNewValue) {
	AtomicInt32 retries = {};
	Check(atomic.AddInt32(&retries, 3) == 3);
	Check(atomic.AddInt32(&retries, -5) == -2);
	Check(atomic.LoadInt32(&retries) == -2);

	AtomicUint32 wraps = {};
	atomic.StoreUint32(&wraps, uint32Max);
	Check(atomic.AddUint32(&wraps, 1) == 0);  // unsigned arithmetic wraps, as everywhere in C

	AtomicInt64 big = {};
	atomic.StoreInt64(&big, int64Max - 1);
	Check(atomic.AddInt64(&big, 1) == int64Max);

	AtomicUsize bytes = {};
	Check(atomic.AddUsize(&bytes, 4096) == 4096);
}

Test(cframework/concurrency/atomic, SwapReturnsTheOldValue) {
	AtomicUint64 sequence = {};
	atomic.StoreUint64(&sequence, 0x1122334455667788ULL);
	Check(atomic.SwapUint64(&sequence, 7) == 0x1122334455667788ULL);
	Check(atomic.LoadUint64(&sequence) == 7);

	AtomicBool stopping = {};
	Check(atomic.SwapBool(&stopping, true) == false);
	Check(atomic.SwapBool(&stopping, true) == true);
}

Test(cframework/concurrency/atomic, CompareAndSwapWritesOnlyWhenItStillHolds) {
	AtomicInt64 state = {};
	Check(atomic.CompareAndSwapInt64(&state, 0, 5));
	Check(atomic.LoadInt64(&state) == 5);
	Check(!atomic.CompareAndSwapInt64(&state, 0, 9));	// it holds 5 now, not 0
	Check(atomic.LoadInt64(&state) == 5);
}

Test(cframework/concurrency/atomic, PointersAreAtomicToo) {
	uint64 first = 1;
	uint64 second = 2;
	AtomicPointer current = {};
	Check(atomic.LoadPointer(&current) == nil);
	atomic.StorePointer(&current, &first);
	Check(atomic.LoadPointer(&current) == &first);
	Check(atomic.SwapPointer(&current, &second) == &first);
	Check(atomic.CompareAndSwapPointer(&current, &second, nil));
	Check(atomic.LoadPointer(&current) == nil);
}

Test(cframework/concurrency/atomic, SixtyFourBitAtomicsAreAlignedToEight) {
	typedef struct {
		byte flag;
		AtomicUint64 counter;
	} Packed;
	Check(alignof(AtomicInt64) == 8);
	Check(alignof(AtomicUint64) == 8);
	Check(__builtin_offsetof(Packed, counter) == 8);
}

Test(cframework/concurrency/atomic, ThreadsCountWithoutLosingAny) {
	Counters counters = {};
	ThreadRef running[workers];
	for (int32 i = 0; i < workers; i++) {
		running[i] = threads.New(memory.System(), Count, &counters, (ThreadOptions){});
		Check(running[i] != nil);
	}
	for (int32 i = 0; i < workers; i++) {
		Check(threads.Wait(running[i]) == nil);
		threads.Delete(&running[i]);
	}
	Check(atomic.LoadBool(&counters.started));
	Check(atomic.LoadUint64(&counters.total) == (uint64)workers * rounds);
	Check(atomic.LoadInt32(&counters.swapped) == workers * rounds);
}
