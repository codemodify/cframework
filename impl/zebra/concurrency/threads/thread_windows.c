#define WIN32_LEAN_AND_MEAN

#include <cframework/concurrency/threads>
#include <cframework/memory>

#if defined(cframework_os_windows)

#include <process.h>  // _beginthreadex
#include <windows.h>

// _beginthreadex rather than CreateThread, so the C runtime is set up for the thread. The name is set from inside
// the new thread with SetThreadDescription, looked up at run time: Windows 10 before version 1607 has none.

struct Thread {
	HANDLE handle;
	ThreadCode code;
	pointer context;
	error result;
	bool waited;
	wchar_t name[64];
	AllocatorRef allocator;
	pointer cleanup;
};

typedef HRESULT(WINAPI* DescribeThread)(HANDLE thread, PCWSTR description);

static unsigned __stdcall threadStart(pointer argument) {
	ThreadRef thread = argument;
	if (thread->name[0] != 0) {
		HMODULE kernel = GetModuleHandleW(L"kernel32.dll");
		FARPROC found = kernel != nil ? GetProcAddress(kernel, "SetThreadDescription") : nil;
		DescribeThread describe;
		memcpy(&describe, &found, sizeof(describe));  // a function pointer of another type, without a cast warning
		if (describe != nil) {
			describe(GetCurrentThread(), thread->name);
		}
	}
	thread->result = thread->code(thread->context);
	return 0;
}

static void threadJoin(ThreadRef thread) {
	if (!thread->waited) {
		DWORD status = WaitForSingleObject(thread->handle, INFINITE);
		Ensure(status == WAIT_OBJECT_0);  // only a mistake can fail: a thread waiting for itself
		CloseHandle(thread->handle);
		thread->waited = true;
	}
}

static void threadCleanup(pointer object) { threadJoin(object); }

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
	if (options.Name.Length > 0) {
		int length = MultiByteToWideChar(CP_UTF8, 0, options.Name.Data, (int)(options.Name.Length < 60 ? options.Name.Length : 60),
										 thread->name, 63);
		thread->name[length > 0 ? length : 0] = 0;
	}
	if (memory.AddCleanup(allocator, threadCleanup, thread, &thread->cleanup) != nil) {
		cframeworkFree(allocator, thread, 1, sizeof(Thread), alignof(Thread), cframeworkAllocationHere);
		return nil;
	}
	unsigned stack = options.StackSize > 0xFFFFFFFFu ? 0xFFFFFFFFu : (unsigned)options.StackSize;
	uintptr_t handle = _beginthreadex(nil, stack, threadStart, thread, 0, nil);
	if (handle == 0) {
		memory.RemoveCleanup(allocator, thread->cleanup);
		cframeworkFree(allocator, thread, 1, sizeof(Thread), alignof(Thread), cframeworkAllocationHere);
		return nil;
	}
	thread->handle = (HANDLE)handle;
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

// every processor group's: machines with more than 64 processors have several
usize cframework_threads_ProcessorCount(void) {
	DWORD count = GetActiveProcessorCount(ALL_PROCESSOR_GROUPS);
	return count > 0 ? (usize)count : 1;
}

#endif
