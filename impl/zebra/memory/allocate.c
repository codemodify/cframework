#include <cframework/memory>

#include <stdckdint.h>  // checked arithmetic: a size that would overflow is caught, not wrapped

cframeworkDefinePackageError(memory, ErrFull, "full");

pointer cframeworkAllocate(AllocatorRef allocator, usize count, usize size, usize alignment, AllocationSiteRefMC site) {
	Ensure(allocator != nil);
	Ensure(alignment != 0 && (alignment & (alignment - 1)) == 0);
	if (count == 0 || size == 0) {
		return nil;
	}
	usize bytes;
	if (ckd_mul(&bytes, count, size)) {
		return nil;	 // more than memory can hold: reported as out of memory
	}
	return allocator->Allocate(allocator->Context, bytes, alignment, site);
}

void cframeworkFree(AllocatorRef allocator, pointer memory, usize count, usize size, usize alignment, AllocationSiteRefMC site) {
	Ensure(allocator != nil);
	if (memory == nil) {
		return;
	}
	allocator->Free(allocator->Context, memory, count * size, alignment, site);
}

error cframework_memory_AddCleanup(AllocatorRef allocator, CleanupCode cleanup, pointer object, pointerRef handle) {
	Ensure(allocator != nil);
	Ensure(cleanup != nil);
	Ensure(handle != nil);
	*handle = nil;
	if (allocator->AddCleanup == nil) {
		return nil;	 // this allocator never frees in bulk: the object is deleted explicitly
	}
	*handle = allocator->AddCleanup(allocator->Context, cleanup, object);
	return *handle != nil ? nil : errors.OutOfMemory;
}

void cframework_memory_RemoveCleanup(AllocatorRef allocator, pointer handle) {
	Ensure(allocator != nil);
	if (handle == nil || allocator->RemoveCleanup == nil) {
		return;
	}
	allocator->RemoveCleanup(allocator->Context, handle);
}

// ~~~~ the task block's hooks: written once, by the first task's loop thread, and read from any thread

static cframeworkTaskHooks const* taskHooks;

void cframeworkInstallTaskHooks(cframeworkTaskHooks const* hooks) { __atomic_store_n(&taskHooks, hooks, __ATOMIC_RELEASE); }

cframeworkTaskHooks const* cframeworkTaskHooksInstalled(void) { return __atomic_load_n(&taskHooks, __ATOMIC_ACQUIRE); }

