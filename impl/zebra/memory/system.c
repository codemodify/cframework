#include <cframework/memory>

#include <stdckdint.h>  // checked arithmetic: a size that would overflow is caught, not wrapped

#include <stdlib.h>	 // calloc, free

// the alignment calloc guarantees: enough for any standard type
typedef union {
	long double a;
	long long b;
	pointer c;
	void (*d)(void);
} systemNaturalAlignment;

static usize const naturalAlignment = alignof(systemNaturalAlignment);

// Larger alignments get extra room to align by hand; the pointer calloc returned is kept just before the block.
static pointer systemAllocate(pointer context, usize size, usize alignment, AllocationSiteRefMC site) {
	(void)context;
	(void)site;
	if (alignment <= naturalAlignment) {
		return calloc(1, size);
	}
	usize total;
	if (ckd_add(&total, size, alignment) || ckd_add(&total, total, sizeof(pointer))) {
		return nil;
	}
	byteRef raw = calloc(1, total);
	if (raw == nil) {
		return nil;
	}
	uintptr start = (uintptr)(raw + sizeof(pointer));
	uintptr aligned = (start + alignment - 1) & ~(uintptr)(alignment - 1);
	memcpy((byteRef)aligned - sizeof(pointer), &raw, sizeof(pointer));
	return (pointer)aligned;
}

// libc cannot grow in place; shrinking succeeds by keeping the block as it is, which free() handles
static bool systemResize(pointer context, pointer memory, usize size, usize newSize, usize alignment, AllocationSiteRefMC site) {
	(void)context;
	(void)memory;
	(void)alignment;
	(void)site;
	return newSize <= size;
}

static void systemFree(pointer context, pointer memory, usize size, usize alignment, AllocationSiteRefMC site) {
	(void)context;
	(void)size;
	(void)site;
	if (alignment <= naturalAlignment) {
		free(memory);
		return;
	}
	pointer raw;
	memcpy(&raw, (byteRef)memory - sizeof(pointer), sizeof(pointer));
	free(raw);
}

static Allocator systemAllocator = {systemAllocate, systemResize, systemFree, nil, nil, nil};

AllocatorRef cframework_memory_System(void) { return &systemAllocator; }
