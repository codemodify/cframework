#ifndef cframework_impl_zebra_concurrency_task_context_h
#define cframework_impl_zebra_concurrency_task_context_h

// What task.c needs of the platform: a stack to run code on, and switching to and from it. context_unix.c maps the
// stack with a guard page and switches with switch.c's routine; context_windows.c uses fibers. Both tell
// AddressSanitizer and ThreadSanitizer about every switch.

#include <cframework/types>

typedef struct {
	pointer saved;		// unix: the stack pointer while switched away; Windows: the fiber
	pointer memory;		// unix: the mapping, its guard page first
	usize mapped;
	pointer bottom;		// the stack's lowest usable address, and its size: for the sanitizers and Debug's measure
	usize size;
	pointer sanitizer;	// AddressSanitizer's fake stack, or ThreadSanitizer's fiber
} cframeworkContext;

// a stack of at least `size` bytes, which runs entry(argument) when first switched to; entry never returns.
// errors.OutOfMemory when the OS has no room.
[[nodiscard]] error cframeworkContextNew(cframeworkContext* context, usize size, void (*entry)(pointer), pointer argument);
void cframeworkContextDelete(cframeworkContext* context);

// the thread's own context, which the tasks switch back to: the loop's
void cframeworkContextOfThread(cframeworkContext* context);

// leaves `from` (saved, unless `fromEnds`: it never runs again) and takes up `to`; returns when switched back to
void cframeworkContextSwitch(cframeworkContext* from, cframeworkContext* to, bool fromEnds);

// the first thing a new context's entry calls, with the context it came from
void cframeworkContextStarted(cframeworkContext* from);

// Debug: the bytes of the stack ever used, read from the pattern cframeworkContextNew filled it with; 0 elsewhere
usize cframeworkContextUsed(cframeworkContext const* context);

#endif
