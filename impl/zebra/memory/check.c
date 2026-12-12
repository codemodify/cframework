#include <cframework/memory>

#include <stdckdint.h>  // checked arithmetic: a size that would overflow is caught, not wrapped

#include <stdio.h>	// the leak report and the panic messages

// Every block gets a header and guard bytes:  [ header | 16 guard bytes | the caller's memory | 16 guard bytes ]
// A free checks the header, the size and both guards, poisons the memory and holds the block back. When a held
// block finally goes back to the parent, the poison is checked again: a changed byte is a write after free.
// Resize always says no, so a growing list moves and its old storage is poisoned too.
//
// Every thread allocates through the check when it is the program's allocator, so one lock guards its bookkeeping: a
// spinlock from the compiler's builtins, so the memory block needs no thread library. It is never held while the
// parent allocates or frees, nor while memory is poisoned or checked, and it is let go before a panic.

enum { checkGuardSize = 16, checkQuarantine = 64, checkMessageSize = 512 };

static byte const checkGuardByte = 0xFD;
static byte const checkPoisonByte = 0xDD;
static uint64 const checkLiveMagic = 0x4C49424C49564531ULL;	  // "LIBLIVE1"
static uint64 const checkFreedMagic = 0x4C49424652454531ULL;  // "LIBFREE1"

typedef struct CheckBlock {
	uint64 magic;
	struct CheckBlock* previous;  // in the live list, or the quarantine
	struct CheckBlock* next;
	pointer raw;  // what the parent handed out
	usize rawSize;
	usize size;
	usize alignment;
	AllocationSite allocated;
	AllocationSite freed;
} CheckBlock;

struct MemoryCheck {
	Allocator allocator;  // what MemoryCheckAllocator hands out; its Context is the check
	AllocatorRef parent;
	CheckBlock* live;	  // newest first
	CheckBlock* heldOldest;
	CheckBlock* heldNewest;
	usize held;
	uint64 allocations;
	uint64 failAt;	 // 0: none
	uint32 locked;	 // the spinlock
};

static void checkLock(MemoryCheckRef check) {
	while (__atomic_exchange_n(&check->locked, 1, __ATOMIC_ACQUIRE) != 0) {
		while (__atomic_load_n(&check->locked, __ATOMIC_RELAXED) != 0) {
			// another thread is updating the lists; it holds the lock only briefly
		}
	}
}

static void checkUnlock(MemoryCheckRef check) { __atomic_store_n(&check->locked, 0, __ATOMIC_RELEASE); }

static AllocationSite const checkUnknownSite = {.File = {"an unknown place", 16}};

// where the program's own code starts, so a place in it is given as an offset that addr2line or llvm-symbolizer
// turn into a file and line
#if defined(cframework_os_windows)
extern char const __ImageBase[];
#define checkImageBase ((uintptr)__ImageBase)
#elif defined(cframework_os_darwin)
extern char const _mh_execute_header[];
#define checkImageBase ((uintptr)_mh_execute_header)
#else
extern char const __ehdr_start[] __attribute__((weak));	// every ELF linker defines it
#define checkImageBase ((uintptr)__ehdr_start)
#endif

uintptr cframeworkProgramOffset(uintptr address) {
	return address - (checkImageBase != 0 && address > checkImageBase ? checkImageBase : 0);
}

// "at main.c:12 in Report", or, for a package's function, "by strings.NewBuilder, called from the program at 0x1a2b"
static void checkWhere(char* text, usize size, AllocationSite site) {
	if (site.Caller != 0) {
		snprintf(text, size, "by %.*s, called from the program at 0x%llx", (int)site.Function.Length, site.Function.Data,
				 (unsigned long long)cframeworkProgramOffset(site.Caller));
	} else if (site.Line == 0) {
		snprintf(text, size, "at %.*s", (int)site.File.Length, site.File.Data);	 // no site: only Debug records them
	} else {
		snprintf(text, size, "at %.*s:%d in %.*s", (int)site.File.Length, site.File.Data, (int)site.Line, (int)site.Function.Length,
				 site.Function.Data);
	}
}

static AllocationSite checkSite(AllocationSiteRefMC site) { return site != nil ? *site : checkUnknownSite; }

static byteRef checkMemoryOf(CheckBlock* block) { return (byteRef)(block + 1) + checkGuardSize; }

static CheckBlock* checkBlockOf(pointer memory) { return (CheckBlock*)((byteRef)memory - checkGuardSize) - 1; }

static bool checkFilled(byteRefMC bytes, usize length, byte value) {
	for (usize i = 0; i < length; i++) {
		if (bytes[i] != value) {
			return false;
		}
	}
	return true;
}

// ~~~~ panics with what went wrong, where the block came from, and where it went; `locked` is the check whose lock
// the caller holds, or nil

[[noreturn]] static void checkPanic(MemoryCheckRef locked, char const* message, AllocationSiteRefMC site) {
	if (locked != nil) {
		checkUnlock(locked);  // so a program that catches panics (the tests) can go on using the check
	}
	char text[checkMessageSize];
	int length = snprintf(text, sizeof(text), "%s", message);
	if (length < 0) {
		length = 0;
	}
	string file = NewStringOf(__FILE__);
	int32 line = __LINE__;
	string function = NewStringOf("MemoryCheck");
	if (site != nil) {
		file = site->File;
		line = site->Line;
		function = site->Function;
	}
	cframeworkPanic((string){text, (usize)length < sizeof(text) ? (usize)length : sizeof(text) - 1}, file, line, function);
}

static void checkDescribe(char* text, usize size, char const* what, CheckBlock* block) {
	char where[checkMessageSize / 2];
	checkWhere(where, sizeof(where), block->allocated);
	snprintf(text, size, "%s: %zu bytes allocated %s", what, block->size, where);
}

static void checkGuards(MemoryCheckRef locked, CheckBlock* block, AllocationSiteRefMC site) {
	char text[checkMessageSize];
	byteRef memory = checkMemoryOf(block);
	if (!checkFilled(memory - checkGuardSize, checkGuardSize, checkGuardByte)) {
		checkDescribe(text, sizeof(text), "written before the start of a block", block);
		checkPanic(locked, text, site);
	}
	if (!checkFilled(memory + block->size, checkGuardSize, checkGuardByte)) {
		checkDescribe(text, sizeof(text), "written past the end of a block", block);
		checkPanic(locked, text, site);
	}
}

// ~~~~ the held-back blocks

// checks a block that has left the quarantine and gives it back to the parent; without the lock, since the block
// is in no list any more
static void checkRelease(MemoryCheckRef check, CheckBlock* block) {
	if (!checkFilled(checkMemoryOf(block), block->size, checkPoisonByte)) {
		char text[checkMessageSize];
		char allocated[checkMessageSize / 3];
		char freed[checkMessageSize / 3];
		checkWhere(allocated, sizeof(allocated), block->allocated);
		checkWhere(freed, sizeof(freed), block->freed);
		snprintf(text, sizeof(text), "use after free: %zu bytes allocated %s, freed %s, written after it was freed", block->size, allocated,
				 freed);
		checkPanic(nil, text, nil);
	}
	checkGuards(nil, block, nil);
	block->magic = 0;
	cframeworkFree(check->parent, block->raw, 1, block->rawSize, alignof(CheckBlock), nil);
}

// adds a block to the quarantine, under the lock; returns the oldest one when the quarantine is full, or nil
static CheckBlock* checkHold(MemoryCheckRef check, CheckBlock* block) {
	block->next = nil;
	block->previous = check->heldNewest;
	if (check->heldNewest != nil) {
		check->heldNewest->next = block;
	} else {
		check->heldOldest = block;
	}
	check->heldNewest = block;
	check->held++;
	if (check->held <= checkQuarantine) {
		return nil;
	}
	CheckBlock* oldest = check->heldOldest;
	check->heldOldest = oldest->next;
	check->heldOldest->previous = nil;
	check->held--;
	return oldest;
}

// ~~~~ the allocator

static pointer checkAllocate(pointer context, usize size, usize alignment, AllocationSiteRefMC site) {
	MemoryCheckRef check = context;
	checkLock(check);
	check->allocations++;
	bool fail = check->failAt != 0 && check->allocations == check->failAt;
	if (fail) {
		check->failAt = 0;
	}
	checkUnlock(check);
	if (fail) {
		return nil;
	}
	if (alignment < alignof(CheckBlock)) {
		alignment = alignof(CheckBlock);
	}
	usize overhead = sizeof(CheckBlock) + 2 * checkGuardSize + alignment;
	usize rawSize;
	if (ckd_add(&rawSize, size, overhead)) {
		return nil;
	}
	byteRef raw = cframeworkAllocate(check->parent, 1, rawSize, alignof(CheckBlock), nil);
	if (raw == nil) {
		return nil;
	}
	uintptr first = (uintptr)(raw + sizeof(CheckBlock) + checkGuardSize);
	byteRef memory = (byteRef)((first + alignment - 1) & ~(uintptr)(alignment - 1));
	CheckBlock* block = checkBlockOf(memory);
	block->magic = checkLiveMagic;
	block->raw = raw;
	block->rawSize = rawSize;
	block->size = size;
	block->alignment = alignment;
	block->allocated = checkSite(site);
	memset(memory - checkGuardSize, checkGuardByte, checkGuardSize);
	memset(memory + size, checkGuardByte, checkGuardSize);
	block->previous = nil;
	checkLock(check);
	block->next = check->live;
	if (check->live != nil) {
		check->live->previous = block;
	}
	check->live = block;
	checkUnlock(check);
	return memory;	// zero already: the parent's memory is zeroed
}

static bool checkResize(pointer context, pointer memory, usize size, usize newSize, usize alignment, AllocationSiteRefMC site) {
	(void)context;
	(void)memory;
	(void)size;
	(void)newSize;
	(void)alignment;
	(void)site;
	return false;
}

static void checkFree(pointer context, pointer memory, usize size, usize alignment, AllocationSiteRefMC site) {
	MemoryCheckRef check = context;
	char text[checkMessageSize];
	CheckBlock* block = checkBlockOf(memory);
	checkLock(check);
	if (block->magic == checkFreedMagic) {
		checkDescribe(text, sizeof(text), "freed twice", block);
		checkPanic(check, text, site);
	}
	if (block->magic != checkLiveMagic) {
		checkPanic(check, "free of memory this memory check did not hand out", site);
	}
	if (alignment < alignof(CheckBlock)) {
		alignment = alignof(CheckBlock);
	}
	if (size != block->size || alignment != block->alignment) {
		char described[checkMessageSize - 64];	// leaves room for the rest, so the message always fits
		checkDescribe(described, sizeof(described), "freed with the wrong size", block);
		snprintf(text, sizeof(text), "%s, freed as %zu bytes", described, size);
		checkPanic(check, text, site);
	}
	checkGuards(check, block, site);

	if (block->previous != nil) {
		block->previous->next = block->next;
	} else {
		check->live = block->next;
	}
	if (block->next != nil) {
		block->next->previous = block->previous;
	}
	block->magic = checkFreedMagic;	 // from here on, a second free of it panics
	block->freed = checkSite(site);
	checkUnlock(check);

	memset(memory, checkPoisonByte, block->size);
	checkLock(check);
	CheckBlock* oldest = checkHold(check, block);
	checkUnlock(check);
	if (oldest != nil) {
		checkRelease(check, oldest);
	}
}

// ~~~~

MemoryCheckRef cframework_memory_NewCheck(AllocatorRef parent) {
	Ensure(parent != nil);
	MemoryCheckRef check = cframeworkAllocate(parent, 1, sizeof(MemoryCheck), alignof(MemoryCheck), nil);
	if (check == nil) {
		return nil;
	}
	check->allocator = (Allocator){checkAllocate, checkResize, checkFree, nil, nil, check};
	check->parent = parent;
	return check;
}

AllocatorRef cframework_memory_CheckAllocator(MemoryCheckRef check) {
	Ensure(check != nil);
	return &check->allocator;
}

usize cframework_memory_CheckReport(MemoryCheckRef check) {
	Ensure(check != nil);
	usize leaks = 0;
	checkLock(check);
	for (CheckBlock* block = check->live; block != nil; block = block->next) {
		char text[checkMessageSize];
		checkDescribe(text, sizeof(text), "leak", block);
		fprintf(stderr, "%s\n", text);
		leaks++;
	}
	checkUnlock(check);
	return leaks;
}

void cframework_memory_CheckFailAllocation(MemoryCheckRef check, usize number) {
	Ensure(check != nil);
	Ensure(number != 0);
	checkLock(check);
	check->failAt = check->allocations + number;
	checkUnlock(check);
}

void cframework_memory_DeleteCheck(MemoryCheckRefRef check) {
	Ensure(check != nil);
	MemoryCheckRef deleting = *check;
	if (deleting == nil) {
		return;
	}
	while (deleting->heldOldest != nil) {
		CheckBlock* oldest = deleting->heldOldest;
		deleting->heldOldest = oldest->next;
		checkRelease(deleting, oldest);
	}
	while (deleting->live != nil) {
		CheckBlock* leaked = deleting->live;
		deleting->live = leaked->next;
		cframeworkFree(deleting->parent, leaked->raw, 1, leaked->rawSize, alignof(CheckBlock), nil);
	}
	cframeworkFree(deleting->parent, deleting, 1, sizeof(MemoryCheck), alignof(MemoryCheck), nil);
	*check = nil;
}
