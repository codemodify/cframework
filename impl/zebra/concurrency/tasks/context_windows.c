#define WIN32_LEAN_AND_MEAN

#include "context.h"

#if defined(cframework_os_windows)

#include <windows.h>

// Fibers: Windows switches the stack, the registers and its own per-thread records (the exception chain, the stack
// limits), which no hand-written switch would know about. The stack's guard pages are Windows' own.

error cframeworkContextNew(cframeworkContext* context, usize size, void (*entry)(pointer), pointer argument) {
	*context = (cframeworkContext){};
	context->saved = CreateFiberEx(size, size, FIBER_FLAG_FLOAT_SWITCH, (LPFIBER_START_ROUTINE)(void (*)(void))entry, argument);
	if (context->saved == nil) {
		return errors.OutOfMemory;
	}
	context->size = size;
	return nil;
}

void cframeworkContextDelete(cframeworkContext* context) {
	if (context->saved != nil) {
		DeleteFiber(context->saved);
	}
	*context = (cframeworkContext){};
}

void cframeworkContextOfThread(cframeworkContext* context) {
	*context = (cframeworkContext){};
	context->saved = IsThreadAFiber() ? GetCurrentFiber() : ConvertThreadToFiberEx(nil, FIBER_FLAG_FLOAT_SWITCH);
}

void cframeworkContextSwitch(cframeworkContext* from, cframeworkContext* to, bool fromEnds) {
	(void)from, (void)fromEnds;
	SwitchToFiber(to->saved);
}

void cframeworkContextStarted(cframeworkContext* from) { (void)from; }

usize cframeworkContextUsed(cframeworkContext const* context) {
	(void)context;
	return 0;
}

#endif
