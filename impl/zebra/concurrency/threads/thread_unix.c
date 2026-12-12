// pthread names and the stack minimum need more than strict C99 shows; asked for before any system header
#define _GNU_SOURCE

#include <cframework/concurrency/threads>
#include <cframework/memory>

#if defined(cframework_os_unix)

#include <limits.h>	  // PTHREAD_STACK_MIN
#include <pthread.h>
#include <unistd.h>	  // sysconf

#if defined(__GLIBC__)
#include <link.h>  // dl_iterate_phdr
#endif

#if defined(cframework_os_linux)
#include <sched.h>	// sched_getaffinity
#endif

// The thread record comes from the caller's allocator. With an arena, the record registers a cleanup first, so
// deleting the arena waits for the thread before its memory goes; if starting the thread then fails, the cleanup
// is removed again. The name is set by the new thread itself, because macOS can only name the calling thread.

struct Thread {
	pthread_t handle;
	ThreadCode code;
	pointer context;
	error result;
	bool waited;
	char name[16];	// Linux keeps 15 bytes and the terminator
	AllocatorRef allocator;
	pointer cleanup;
};

static pointer threadStart(pointer argument) {
	ThreadRef thread = argument;
	if (thread->name[0] != 0) {
#if defined(cframework_os_linux)
		pthread_setname_np(pthread_self(), thread->name);
#elif defined(cframework_os_darwin)
		pthread_setname_np(thread->name);
#endif
	}
	thread->result = thread->code(thread->context);
	return nil;
}

static void threadJoin(ThreadRef thread) {
	if (!thread->waited) {
		int status = pthread_join(thread->handle, nil);
		Ensure(status == 0);  // only a mistake can fail: waiting for itself, or for a thread another one waits for
		thread->waited = true;
	}
}

// what an arena runs when it is deleted: the thread must be done before its memory goes
static void threadCleanup(pointer object) { threadJoin(object); }

#if defined(__GLIBC__)
static int threadAddStaticStorage(struct dl_phdr_info* module, size_t size, pointer total) {
	(void)size;
	for (ElfW(Half) i = 0; i < module->dlpi_phnum; i++) {
		if (module->dlpi_phdr[i].p_type == PT_TLS) {
			*(usizeRef)total += module->dlpi_phdr[i].p_memsz + module->dlpi_phdr[i].p_align;
		}
	}
	return 0;
}
#endif

// what the C library takes out of a thread's stack for itself. glibc puts the thread-local storage of the program
// and its libraries, and the guard page, inside the size asked for; musl adds its own on top, as cframework does here
// for glibc. Without it a program with much thread-local storage (zig's Debug runtime has 256 KB) cannot start a
// thread with a small stack at all.
static usize threadStackOverhead(usize page) {
	usize overhead = 0;
#if defined(__GLIBC__)
	dl_iterate_phdr(threadAddStaticStorage, &overhead);
	overhead += page;
#else
	(void)page;
#endif
	return overhead;
}

// usable stack of at least the size asked for: raised to what pthread accepts (newer glibc gives PTHREAD_STACK_MIN
// at run time), plus what the C library takes, rounded up to whole pages
static usize threadStackSize(usize requested) {
	usize page = (usize)sysconf(_SC_PAGESIZE);
	usize minimum = (usize)PTHREAD_STACK_MIN;
	usize size = requested < minimum ? minimum : requested;
	usize overhead = threadStackOverhead(page);
	if (size > usizeMax - overhead - page) {
		return size;  // absurdly large: pthread refuses it, and NewThread returns nil
	}
	size += overhead;
	return (size + page - 1) / page * page;
}

ThreadRef cframework_threads_New(AllocatorRef allocator, ThreadCode code, pointer context, ThreadOptions options) {
	Ensure(allocator != nil);
	Ensure(code != nil);
	ThreadRef thread = cframeworkAllocate(allocator, 1, sizeof(Thread), alignof(Thread), cframeworkAllocationHere);
	if (thread == nil) {
		return nil;
	}
	thread->code = code;
	thread->context = context;
	thread->allocator = allocator;
	usize nameLength = options.Name.Length < sizeof(thread->name) - 1 ? options.Name.Length : sizeof(thread->name) - 1;
	if (nameLength > 0) {
		memcpy(thread->name, options.Name.Data, nameLength);
	}

	if (memory.AddCleanup(allocator, threadCleanup, thread, &thread->cleanup) != nil) {
		cframeworkFree(allocator, thread, 1, sizeof(Thread), alignof(Thread), cframeworkAllocationHere);
		return nil;
	}

	pthread_attr_t attributes;
	bool started = pthread_attr_init(&attributes) == 0;
	if (started && options.StackSize != 0) {
		started = pthread_attr_setstacksize(&attributes, threadStackSize(options.StackSize)) == 0;
	}
	if (started) {
		started = pthread_create(&thread->handle, &attributes, threadStart, thread) == 0;
		pthread_attr_destroy(&attributes);
	}
	if (!started) {
		memory.RemoveCleanup(allocator, thread->cleanup);
		cframeworkFree(allocator, thread, 1, sizeof(Thread), alignof(Thread), cframeworkAllocationHere);
		return nil;
	}
	return thread;
}

error cframework_threads_Wait(ThreadRef thread) {
	Ensure(thread != nil);
	threadJoin(thread);
	return thread->result;
}

void cframework_threads_Delete(ThreadRefRef thread) {
	Ensure(thread != nil);
	ThreadRef deleting = *thread;
	if (deleting == nil) {
		return;
	}
	threadJoin(deleting);
	memory.RemoveCleanup(deleting->allocator, deleting->cleanup);
	cframeworkFree(deleting->allocator, deleting, 1, sizeof(Thread), alignof(Thread), cframeworkAllocationHere);
	*thread = nil;
}

// Linux counts the processors this process is allowed (taskset, container CPU sets), not all that are online
usize cframework_threads_ProcessorCount(void) {
#if defined(cframework_os_linux)
	cpu_set_t allowed;
	if (sched_getaffinity(0, sizeof(allowed), &allowed) == 0 && CPU_COUNT(&allowed) > 0) {
		return (usize)CPU_COUNT(&allowed);
	}
#endif
	long online = sysconf(_SC_NPROCESSORS_ONLN);
	return online > 0 ? (usize)online : 1;
}

#endif
