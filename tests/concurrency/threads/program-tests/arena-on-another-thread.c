// expect exit: 0
// expect exit (debug, unix): 134
// expect exit (debug, windows): 3
// expect stderr (debug): panic: an arena used from a thread other than the one that made it
#include <cframework/concurrency/threads>
#include <cframework/memory>
#include <cframework/runtime>

// the arena's owner waits while the other thread uses it, so only Debug's check notices
static error UseTheArena(pointer context) {
	uint64Ref value = NewValue(memory.ArenaAllocator(context), uint64);
	return value != nil ? nil : errors.OutOfMemory;
}

error Main() {
	AllocatorRef allocator = runtime.Allocator();
	ArenaRef arena = memory.NewArena(allocator);
	if (arena == nil) {
		return errors.OutOfMemory;
	}
	ThreadRef thread = threads.New(allocator, UseTheArena, arena, (ThreadOptions){});
	if (thread == nil) {
		memory.DeleteArena(&arena);
		return errors.OutOfMemory;
	}
	error err = threads.Wait(thread);
	threads.Delete(&thread);
	memory.DeleteArena(&arena);
	return err;
}
