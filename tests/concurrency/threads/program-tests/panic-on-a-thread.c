// expect exit (unix): 134
// expect exit (windows): 3
// expect stderr: panic: the worker gave up
// expect stderr: panic-on-a-thread.c:10 in GiveUp
#include <cframework/concurrency/threads>
#include <cframework/runtime>

static error GiveUp(pointer context) {
	(void)context;
	Panic("the worker gave up");
}

error Main() {
	AllocatorRef allocator = runtime.Allocator();
	ThreadRef worker = threads.New(allocator, GiveUp, nil, (ThreadOptions){.Name = NewStringOf("worker")});
	if (worker == nil) {
		return errors.OutOfMemory;
	}
	error err = threads.Wait(worker);  // never returns: a panic on any thread ends the whole process
	threads.Delete(&worker);
	return err;
}
