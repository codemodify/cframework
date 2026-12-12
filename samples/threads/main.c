//
// threads: started at once and always waited for; each one's error comes back from the wait.
//
//		brick build && output/linux-amd64-debug/threads
//

#include <cframework/concurrency/threads>
#include <cframework/os>
#include <cframework/runtime>
#include <cframework/strings>

// each thread sums its own part: nothing is shared, so nothing needs a lock
typedef struct {
	uint64 from;
	uint64 to;
	uint64 sum;
} Part;
DefineRef(Part);

static error Sum(pointer context) {
	PartRef part = context;
	for (uint64 i = part->from; i < part->to; i++) {
		part->sum += i;
	}
	return part->to > part->from ? nil : errors.Usage;	// a thread's error, given back by threads.Wait
}

error Main() {
	AllocatorRef allocator = runtime.Allocator();
	enum { count = 4, each = 250000 };
	Part parts[count];
	ThreadRef running[count];
	for (uint64 i = 0; i < count; i++) {
		parts[i] = (Part){i * each + 1, (i + 1) * each + 1, 0};
		running[i] = threads.New(allocator, Sum, &parts[i], (ThreadOptions){.Name = NewStringOf("summer")});
	}
	uint64 total = 0;
	error err = nil;
	for (usize i = 0; i < count; i++) {
		error ended = running[i] != nil ? threads.Wait(running[i]) : errors.OutOfMemory;
		err = err != nil ? err : ended;
		threads.Delete(&running[i]);
		total += parts[i].sum;
	}
	os.WriteStdout(strings.Format("{} threads on {} processors summed 1 to {}: {}\n", FormatInt(count), FormatUint(threads.ProcessorCount()),
				  FormatInt(count * each), FormatUint(total)));
	return err;
}
