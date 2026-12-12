// MAP_ANONYMOUS and MAP_STACK (glibc hides them in strict C); asked for before any system header
#define _GNU_SOURCE
#if defined(__APPLE__)
#define _DARWIN_C_SOURCE
#endif

#include "context.h"
#include "switch.h"

#if defined(cframework_os_unix)

#include <sys/mman.h>
#include <unistd.h>

#if defined(__SANITIZE_ADDRESS__)
#define cframeworkAddressSanitizer 1
#elif defined(__has_feature)
#if __has_feature(address_sanitizer)
#define cframeworkAddressSanitizer 1
#endif
#endif
#if defined(__SANITIZE_THREAD__)
#define cframeworkThreadSanitizer 1
#elif defined(__has_feature)
#if __has_feature(thread_sanitizer)
#define cframeworkThreadSanitizer 1
#endif
#endif

#if defined(cframeworkAddressSanitizer)
void __sanitizer_start_switch_fiber(void** fakeStackSave, void const* bottom, usize size);
void __sanitizer_finish_switch_fiber(void* fakeStackSave, void const** bottomOld, usize* sizeOld);
#endif
#if defined(cframeworkThreadSanitizer)
void* __tsan_get_current_fiber(void);
void* __tsan_create_fiber(unsigned flags);
void __tsan_destroy_fiber(void* fiber);
void __tsan_switch_to_fiber(void* fiber, unsigned flags);
#endif

enum { contextPattern = 0xA5 };	 // what Debug fills a new stack with, to measure how much of it was used

error cframeworkContextNew(cframeworkContext* context, usize size, void (*entry)(pointer), pointer argument) {
	*context = (cframeworkContext){};
	usize page = (usize)sysconf(_SC_PAGESIZE);
	usize usable = (size + page - 1) / page * page;
	int flags = MAP_PRIVATE | MAP_ANONYMOUS;
#if defined(MAP_STACK) && defined(cframework_os_linux)
	flags |= MAP_STACK;
#endif
	byteRef memory = mmap(nil, usable + page, PROT_READ | PROT_WRITE, flags, -1, 0);
	if (memory == MAP_FAILED) {
		return errors.OutOfMemory;
	}
	if (mprotect(memory, page, PROT_NONE) != 0) {	// the guard page: an overflow stops here, at once
		munmap(memory, usable + page);
		return errors.OutOfMemory;
	}
	context->memory = memory;
	context->mapped = usable + page;
	context->bottom = memory + page;
	context->size = usable;
#if defined(cframework_mode_debug)
	memset(context->bottom, contextPattern, usable);
#endif
	context->saved = cframeworkTaskStack(memory + page + usable, entry, argument);
#if defined(cframeworkThreadSanitizer)
	context->sanitizer = __tsan_create_fiber(0);
#endif
	return nil;
}

void cframeworkContextDelete(cframeworkContext* context) {
#if defined(cframeworkThreadSanitizer)
	if (context->sanitizer != nil) {
		__tsan_destroy_fiber(context->sanitizer);
	}
#endif
	if (context->memory != nil) {
		munmap(context->memory, context->mapped);
	}
	*context = (cframeworkContext){};
}

void cframeworkContextOfThread(cframeworkContext* context) {
	*context = (cframeworkContext){};
#if defined(cframeworkThreadSanitizer)
	context->sanitizer = __tsan_get_current_fiber();
#endif
}

void cframeworkContextSwitch(cframeworkContext* from, cframeworkContext* to, bool fromEnds) {
#if defined(cframeworkAddressSanitizer)
	__sanitizer_start_switch_fiber(fromEnds ? nil : &from->sanitizer, to->bottom, to->size);
#endif
#if defined(cframeworkThreadSanitizer)
	__tsan_switch_to_fiber(to->sanitizer, 0);
#endif
	(void)fromEnds;
	cframeworkTaskSwitch(&from->saved, to->saved);
#if defined(cframeworkAddressSanitizer)
	__sanitizer_finish_switch_fiber(from->sanitizer, nil, nil);
#endif
}

void cframeworkContextStarted(cframeworkContext* from) {
#if defined(cframeworkAddressSanitizer)
	void const* bottom = nil;
	usize size = 0;
	__sanitizer_finish_switch_fiber(nil, &bottom, &size);
	if (from->bottom == nil) {
		from->bottom = (pointer)bottom;	 // the thread's own stack, which only now becomes known
		from->size = size;
	}
#else
	(void)from;
#endif
}

usize cframeworkContextUsed(cframeworkContext const* context) {
#if defined(cframework_mode_debug)
	byte const* bytes = context->bottom;
	usize untouched = 0;
	while (untouched < context->size && bytes[untouched] == contextPattern) {
		untouched++;
	}
	return context->size - untouched;
#else
	(void)context;
	return 0;
#endif
}

#endif
