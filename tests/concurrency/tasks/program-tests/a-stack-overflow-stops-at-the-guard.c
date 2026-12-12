// a task that runs past the end of its stack stops at the guard page below it, at once, instead of writing over
// whatever lies there; a sanitizer, when one watches, catches it and reports it instead
// expect exit (unix, unsanitized): 139
// expect exit (unix, sanitized): 1
// expect exit (windows): -1073741571
#include <cframework/concurrency/eventloop>
#include <cframework/concurrency/tasks>
#include <cframework/runtime>

static uint64 Deep(uint64 depth) {
	volatile byte room[256];  // a frame no compiler can drop
	room[0] = (byte)depth;
	return depth == 0 ? room[0] : Deep(depth - 1) + room[0];  // not a tail call: every frame stays
}

static error Overflow(pointer context) {
	(void)context;
	return Deep(1000000) == 0 ? nil : errors.System;  // far more than 16 KB
}

error Main() {
	AllocatorRef allocator = runtime.Allocator();
	EventLoopRef loop = eventloop.New(allocator);
	if (loop == nil || tasks.Go(loop, Overflow, nil, (TaskOptions){.StackSize = 16 * 1024}) != nil) {
		return errors.OutOfMemory;
	}
	error err = eventloop.Run(loop);
	eventloop.Delete(&loop);
	return err;
}
