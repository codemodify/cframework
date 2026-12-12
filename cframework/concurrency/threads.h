#ifndef cframework_concurrency_threads_h
#define cframework_concurrency_threads_h

//
// cframework/concurrency/threads: threads, started at once and always waited for.
// design.md section 12 ("Thread"); under-the-hood.md section 5.
//
//		error ResolveHost(pointer context) { LookupRef lookup = context; ...; return nil; }
//
//		ThreadRef resolver = threads.New(allocator, ResolveHost, lookup, (ThreadOptions){.Name = NewStringOf("dns")});
//		if (resolver == nil) return errors.OutOfMemory;
//		...
//		error err = threads.Wait(resolver);
//		threads.Delete(&resolver);
//
// No detached threads: every thread is waited for by its owner, through ThreadWait, DeleteThread or its arena,
// so a thread never outlives the memory it uses. A panic on any thread ends the whole process.
//

#include <cframework/memory>
#include <cframework/types>

typedef error (*ThreadCode)(pointer context);

typedef struct {
	string Name;	  // optional; shown in debuggers, `top -H` and crash logs; Linux keeps the first 15 bytes
	usize StackSize;  // optional; 0 means the platform default
} ThreadOptions;	  // the zero value means all defaults

typedef struct Thread Thread;
DefineRef(Thread);

// starts running at once; nil: out of memory, or the OS cannot start another thread
ThreadRef cframework_threads_New(AllocatorRef allocator, ThreadCode code, pointer context, ThreadOptions options);

// waits until the thread finishes; returns what its code returned. One thread waits for it, any number of times.
[[nodiscard]] error cframework_threads_Wait(ThreadRef thread);

// waits if it is still running, frees it, sets the reference to nil; usable with Deferred
void cframework_threads_Delete(ThreadRefRef thread);

// the processors this process may run on, at least 1: how many things are worth doing at once
usize cframework_threads_ProcessorCount(void);

// ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~
// The package: cframework_threads_<Name> above is called or read as threads.<Name>. The table is constant, so an
// optimised build calls the functions directly and folds the constants.

typedef struct {
	typeof(cframework_threads_New)* New;
	typeof(cframework_threads_Wait)* Wait cframeworkMustUse;
	typeof(cframework_threads_Delete)* Delete;
	typeof(cframework_threads_ProcessorCount)* ProcessorCount;
} cframeworkThreadsPackage;

[[maybe_unused]] static cframeworkThreadsPackage const threads = {
	.New = cframework_threads_New,
	.Wait = cframework_threads_Wait,
	.Delete = cframework_threads_Delete,
	.ProcessorCount = cframework_threads_ProcessorCount,
};

#endif
