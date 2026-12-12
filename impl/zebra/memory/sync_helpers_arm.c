#include <cframework/types>

// ARMv5 has no LDREX and STREX, so the compiler turns every atomic operation into a call to a __sync_* helper. GCC's
// libgcc has them (built on the kernel's helper page); zig's runtime does not, so cframework supplies them here: each
// takes one lock, held with SWP, the one atomic instruction ARMv5 has, which works on every kernel. A busy lock
// yields the processor, since ARMv5 machines have one and the holder needs it to finish. In the memory block,
// because every program has it, the memory check's own spinlock included.

#if defined(cframework_os_linux) && defined(cframework_arm_v5)

#include <sched.h>

static unsigned int volatile helperLock;

static void helpersLock(void) {
	for (;;) {
		unsigned int before;
		__asm__ volatile("swp %0, %1, [%2]" : "=&r"(before) : "r"(1u), "r"(&helperLock) : "memory");
		if (before == 0) {
			return;
		}
		sched_yield();
	}
}

static void helpersUnlock(void) {
	__asm__ volatile("" ::: "memory");
	helperLock = 0;
}

// the compiler reserves the __sync names, so the functions have names of their own and the __sync ones only as
// their symbols
#define cframeworkSymbol(name) __asm__(#name)

#define cframeworkFetchThen(name, size, type, operation)                                                      \
	type helperFetch_##name##_##size(type volatile* at, type value) cframeworkSymbol(__sync_fetch_and_##name##_##size); \
	type helperFetch_##name##_##size(type volatile* at, type value) {                                     \
		helpersLock();                                                                                     \
		type before = *at;                                                                                 \
		*at = (type)(operation);                                                                           \
		helpersUnlock();                                                                                   \
		return before;                                                                                     \
	}                                                                                                      \
	type helperThen_##name##_##size(type volatile* at, type value) cframeworkSymbol(__sync_##name##_and_fetch_##size); \
	type helperThen_##name##_##size(type volatile* at, type value) {                                      \
		helpersLock();                                               \
		type before = *at;                                           \
		type after = (type)(operation);                              \
		*at = after;                                                 \
		helpersUnlock();                                             \
		return after;                                                \
	}

// the minimum and maximum, which zig's own runtime asks for; signed is `stype`
#define cframeworkFetchOnly(name, size, type, operation)                                                       \
	type helperFetch_##name##_##size(type volatile* at, type value) cframeworkSymbol(__sync_fetch_and_##name##_##size); \
	type helperFetch_##name##_##size(type volatile* at, type value) {                                     \
		helpersLock();                                                                                     \
		type before = *at;                                                                                 \
		*at = (type)(operation);                                                                           \
		helpersUnlock();                                                                                   \
		return before;                                                                                     \
	}

#define cframeworkHelpers(size, type, stype)                                                  \
	cframeworkFetchOnly(umin, size, type, before < value ? before : value)                   \
	cframeworkFetchOnly(umax, size, type, before > value ? before : value)                   \
	cframeworkFetchOnly(min, size, type, (stype)before < (stype)value ? before : value)      \
	cframeworkFetchOnly(max, size, type, (stype)before > (stype)value ? before : value)      \
	cframeworkFetchThen(add, size, type, before + value)                                     \
	cframeworkFetchThen(sub, size, type, before - value)                                     \
	cframeworkFetchThen(and, size, type, before & value)                                     \
	cframeworkFetchThen(or, size, type, before | value)                                      \
	cframeworkFetchThen(xor, size, type, before ^ value)                                     \
	cframeworkFetchThen(nand, size, type, ~(before & value))                                 \
	type helperSwapIf_##size(type volatile* at, type expected, type wanted) cframeworkSymbol(__sync_val_compare_and_swap_##size); \
	type helperSwapIf_##size(type volatile* at, type expected, type wanted) {                \
		helpersLock();                                                                     \
		type before = *at;                                                                 \
		if (before == expected) {                                                          \
			*at = wanted;                                                                  \
		}                                                                                  \
		helpersUnlock();                                                                   \
		return before;                                                                     \
	}                                                                                      \
	bool helperSwappedIf_##size(type volatile* at, type expected, type wanted) cframeworkSymbol(__sync_bool_compare_and_swap_##size); \
	bool helperSwappedIf_##size(type volatile* at, type expected, type wanted) {             \
		return helperSwapIf_##size(at, expected, wanted) == expected;                      \
	}                                                                                      \
	type helperSet_##size(type volatile* at, type value) cframeworkSymbol(__sync_lock_test_and_set_##size); \
	type helperSet_##size(type volatile* at, type value) {                                 \
		helpersLock();                                                                     \
		type before = *at;                                                                 \
		*at = value;                                                                       \
		helpersUnlock();                                                                   \
		return before;                                                                     \
	}                                                                                      \
	void helperRelease_##size(type volatile* at) cframeworkSymbol(__sync_lock_release_##size); \
	void helperRelease_##size(type volatile* at) {                                         \
		helpersLock();                                                                     \
		*at = 0;                                                                           \
		helpersUnlock();                                                                   \
	}

cframeworkHelpers(1, uint8, int8)
cframeworkHelpers(2, uint16, int16)
cframeworkHelpers(4, uint32, int32)
cframeworkHelpers(8, uint64, int64)

void helperSynchronize(void) cframeworkSymbol(__sync_synchronize);
void helperSynchronize(void) { __asm__ volatile("" ::: "memory"); }

#endif
