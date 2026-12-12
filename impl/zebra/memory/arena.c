#include <cframework/memory>

#include <stdckdint.h>  // checked arithmetic: a size that would overflow is caught, not wrapped

// Blocks come from the parent: the first is 4 KB, each next one twice the size, up to 64 KB, or as large as an
// allocation needs. Allocation moves a pointer through the newest block. Only the most recent allocation can be
// freed or resized in place; everything else is given back when the arena is deleted.
//
// An arena belongs to one thread. In Debug it remembers that thread by the address of a thread-local variable,
// which is different on every thread, and every call checks it.

enum { arenaFirstBlock = 4 * 1024, arenaLargestBlock = 64 * 1024 };

typedef struct ArenaBlock {
	struct ArenaBlock* previous;
	usize size;	 // bytes of data after this header
	usize used;
} ArenaBlock;

typedef struct ArenaCleanup {
	struct ArenaCleanup* previous;
	CleanupCode cleanup;  // nil once removed
	pointer object;
} ArenaCleanup;

struct Arena {
	Allocator allocator;  // what ArenaAllocator hands out; its Context is the arena
	AllocatorRef parent;
	ArenaBlock* block;	  // the newest block
	usize nextBlockSize;
	byteRef last;		  // the most recent allocation
	usize lastSize;
	ArenaCleanup* cleanups;	 // newest first
#if defined(cframework_mode_debug)
	byteRef thread;	 // the owner's arenaThreadMarker
#endif
};

#if defined(cframework_mode_debug)
static __thread byte arenaThreadMarker;

static void arenaCheckThread(ArenaRef arena) {
	if (arena->thread != &arenaThreadMarker) {
		Panic("an arena used from a thread other than the one that made it");
	}
}
#else
static void arenaCheckThread(ArenaRef arena) { (void)arena; }
#endif

static byteRef blockData(ArenaBlock* block) { return (byteRef)(block + 1); }

static uintptr alignUp(uintptr value, usize alignment) { return (value + alignment - 1) & ~(uintptr)(alignment - 1); }

static bool arenaNewBlock(ArenaRef arena, usize atLeast) {
	usize size = arena->nextBlockSize;
	if (size < atLeast) {
		size = atLeast;
	}
	usize total;
	if (ckd_add(&total, sizeof(ArenaBlock), size)) {
		return false;
	}
	ArenaBlock* block = cframeworkAllocate(arena->parent, 1, total, alignof(ArenaBlock), nil);
	if (block == nil) {
		return false;
	}
	block->previous = arena->block;
	block->size = size;
	block->used = 0;
	arena->block = block;
	if (arena->nextBlockSize < arenaLargestBlock) {
		arena->nextBlockSize *= 2;
	}
	return true;
}

static pointer arenaAllocate(pointer context, usize size, usize alignment, AllocationSiteRefMC site) {
	(void)site;
	ArenaRef arena = context;
	arenaCheckThread(arena);
	for (int32 attempt = 0; attempt < 2; attempt++) {
		ArenaBlock* block = arena->block;
		if (block != nil) {
			uintptr start = alignUp((uintptr)(blockData(block) + block->used), alignment);
			uintptr end = (uintptr)(blockData(block) + block->size);
			if (start <= end && size <= end - start) {
				byteRef memory = (byteRef)start;
				block->used = (usize)(memory + size - blockData(block));
				memset(memory, 0, size);  // freed-and-reused space is not zero any more
				arena->last = memory;
				arena->lastSize = size;
				return memory;
			}
		}
		usize padded;
		if (ckd_add(&padded, size, alignment) || !arenaNewBlock(arena, padded)) {
			return nil;
		}
	}
	return nil;
}

static bool arenaResize(pointer context, pointer memory, usize size, usize newSize, usize alignment, AllocationSiteRefMC site) {
	(void)alignment;
	(void)site;
	ArenaRef arena = context;
	arenaCheckThread(arena);
	if (newSize <= size) {
		if (memory == arena->last) {
			arena->block->used -= size - newSize;
			arena->lastSize = newSize;
		}
		return true;
	}
	if (memory != arena->last) {
		return false;
	}
	ArenaBlock* block = arena->block;
	usize offset = (usize)((byteRef)memory - blockData(block));
	if (newSize > block->size - offset) {
		return false;
	}
	block->used = offset + newSize;
	arena->lastSize = newSize;
	return true;
}

static void arenaFree(pointer context, pointer memory, usize size, usize alignment, AllocationSiteRefMC site) {
	(void)size;
	(void)alignment;
	(void)site;
	ArenaRef arena = context;
	arenaCheckThread(arena);
	if (memory == arena->last) {
		arena->block->used = (usize)((byteRef)memory - blockData(arena->block));
		arena->last = nil;
		arena->lastSize = 0;
	}
}

static pointer arenaAddCleanup(pointer context, CleanupCode cleanup, pointer object) {
	ArenaRef arena = context;
	ArenaCleanup* entry = arenaAllocate(arena, sizeof(ArenaCleanup), alignof(ArenaCleanup), nil);
	if (entry == nil) {
		return nil;
	}
	arena->last = nil;	// the entry must not be undone by a later free of "the most recent allocation"
	entry->previous = arena->cleanups;
	entry->cleanup = cleanup;
	entry->object = object;
	arena->cleanups = entry;
	return entry;
}

static void arenaRemoveCleanup(pointer context, pointer handle) {
	arenaCheckThread(context);
	ArenaCleanup* entry = handle;
	entry->cleanup = nil;
}

ArenaRef cframework_memory_NewArena(AllocatorRef parent) {
	Ensure(parent != nil);
	ArenaRef arena = cframeworkAllocate(parent, 1, sizeof(Arena), alignof(Arena), nil);
	if (arena == nil) {
		return nil;
	}
	arena->allocator = (Allocator){arenaAllocate, arenaResize, arenaFree, arenaAddCleanup, arenaRemoveCleanup, arena};
	arena->parent = parent;
	arena->nextBlockSize = arenaFirstBlock;
#if defined(cframework_mode_debug)
	arena->thread = &arenaThreadMarker;
#endif
	return arena;
}

AllocatorRef cframework_memory_ArenaAllocator(ArenaRef arena) {
	Ensure(arena != nil);
	return &arena->allocator;
}

void cframework_memory_DeleteArena(ArenaRefRef arena) {
	Ensure(arena != nil);
	ArenaRef deleting = *arena;
	if (deleting == nil) {
		return;
	}
	arenaCheckThread(deleting);
	for (ArenaCleanup* entry = deleting->cleanups; entry != nil; entry = entry->previous) {
		CleanupCode cleanup = entry->cleanup;
		if (cleanup != nil) {
			entry->cleanup = nil;  // an object deleting itself from its cleanup finds nothing to remove
			cleanup(entry->object);
		}
	}
	ArenaBlock* block = deleting->block;
	while (block != nil) {
		ArenaBlock* previous = block->previous;
		cframeworkFree(deleting->parent, block, 1, sizeof(ArenaBlock) + block->size, alignof(ArenaBlock), nil);
		block = previous;
	}
	cframeworkFree(deleting->parent, deleting, 1, sizeof(Arena), alignof(Arena), nil);
	*arena = nil;
}
