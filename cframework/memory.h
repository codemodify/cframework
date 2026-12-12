#ifndef cframework_memory_h
#define cframework_memory_h

//
// cframework/memory: the allocator interface and allocators; creating and deleting values, arrays and lists.
// design.md section 8 says what and why; under-the-hood.md section 4 says how.
//
// Anything that allocates takes an allocator explicitly. Memory always comes back zeroed.
//

#include <cframework/types>

// ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~
// The allocator interface. Application code uses the New… / Delete… calls below; anyone can write an
// allocator by filling an `Allocator`.

typedef struct {
	string File;
	int32 Line;
	string Function;
	uintptr Caller;	 // for a package's function (strings.NewBuilder): where it was called from, in the program
} AllocationSite;  // where an allocation or a free was made; the calls below pass it only in Debug
DefineRef(AllocationSite);

// zeroed memory, aligned to `alignment`; nil: out of memory
typedef pointer (*AllocateCode)(pointer context, usize size, usize alignment, AllocationSiteRefMC site);

// grows or shrinks in place only; false: it can't, and the caller allocates, copies and frees
typedef bool (*ResizeCode)(pointer context, pointer memory, usize size, usize newSize, usize alignment, AllocationSiteRefMC site);

// gives memory back; told the size and alignment it was allocated with
typedef void (*FreeCode)(pointer context, pointer memory, usize size, usize alignment, AllocationSiteRefMC site);

// for allocators that free in bulk (arenas): objects holding OS resources register their cleanup
typedef void (*CleanupCode)(pointer object);
typedef pointer (*AddCleanupCode)(pointer context, CleanupCode cleanup, pointer object);  // a handle; nil: out of memory
typedef void (*RemoveCleanupCode)(pointer context, pointer handle);

struct Allocator {
	AllocateCode Allocate;
	ResizeCode Resize;
	FreeCode Free;
	AddCleanupCode AddCleanup;		  // optional
	RemoveCleanupCode RemoveCleanup;  // optional
	pointer Context;
};

#if defined(cframework_mode_debug)
#define cframeworkAllocationHere \
	(&(AllocationSite){.File = NewStringOf(__FILE__), .Line = __LINE__, .Function = {__func__, sizeof(__func__) - 1}})
// inside a package's function: the function's name, and the place in the program that called it
#define cframeworkPackageSite(name) \
	(&(AllocationSite){.Function = cframeworkNameOf(name), .Caller = (uintptr)__builtin_extract_return_addr(__builtin_return_address(0))})
#else
#define cframeworkAllocationHere ((AllocationSiteRefMC)nil)
#define cframeworkPackageSite(name) ((AllocationSiteRefMC)nil)
#endif

// an address in the program as an offset from where the program was loaded, which addr2line or llvm-symbolizer
// turn into a file and line; for panics and the memory check
uintptr cframeworkProgramOffset(uintptr address);

// count * size, checked; size 0 gives nil without being a failure
pointer cframeworkAllocate(AllocatorRef allocator, usize count, usize size, usize alignment, AllocationSiteRefMC site);
void cframeworkFree(AllocatorRef allocator, pointer memory, usize count, usize size, usize alignment, AllocationSiteRefMC site);

// a list or builder reached its Limit, or its storage is full and it has no allocator to move to
cframeworkDeclarePackageError(memory, ErrFull);

// ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~
// The system allocator: the C library's, thread-safe, process-wide

AllocatorRef cframework_memory_System(void);

// ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~
// One value: `SessionRef session = NewValue(allocator, Session);` ... `DeleteValue(allocator, &session);`

// a zeroed T; nil: out of memory
#define NewValue(allocator, T) ((T*)cframeworkAllocate((allocator), 1, sizeof(T), alignof(T), cframeworkAllocationHere))

// frees and sets the reference to nil; a nil reference is ignored
#define DeleteValue(allocator, reference)                                                                  \
	({                                                                                                \
		typeof(reference) cframeworkDeleteReference = (reference);                                   \
		cframeworkFree((allocator), (pointer)*cframeworkDeleteReference, 1, sizeof(**cframeworkDeleteReference), \
					alignof(typeof(**cframeworkDeleteReference)), cframeworkAllocationHere);                    \
		*cframeworkDeleteReference = nil;                                                                \
		(void)0;                                                                                      \
	})

// ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~
// Arrays and lists of a type. `DefineArray(Session);`, next to the type, makes SessionArray, SessionArrayMC,
// SessionList and their references, and these functions. `byte`, `char` and `string` have theirs already
// (byteArrayNew, stringListNew, ...); the other built-in types have their array types, and a file that wants
// their functions says so once: `DefineArrayFunctions(uint32);`. Arrays are passed by value, lists by address.
// Reading, writing, taking part and appending are the built-ins, the same for every type: len, at, part (in
// cframework/types) and append (below).
//
//		SessionArray SessionArrayNew(AllocatorRef allocator, usize count)		  // zeroed; empty when out of memory
//		void SessionArrayDelete(AllocatorRef allocator, SessionArrayRef array)	  // frees, and empties the array
//		SessionArrayMC SessionArrayView(SessionArray array)						  // the same elements, read-only
//		usize SessionArrayCopy(SessionArray to, SessionArrayMC from)			  // as many as fit, overlapping or not
//		void SessionArrayMCDelete(AllocatorRef allocator, SessionArrayMC* array)
//
//		SessionList SessionListNew(AllocatorRef allocator, ListOptions options)	  // grows from the allocator
//		SessionList SessionListOf(SessionArray storage, AllocatorRef allocator, ListOptions options)
//		error SessionListAppendMany(SessionListRef list, SessionArrayMC values)	  // all of them, or none
//		SessionArrayMC SessionListView(SessionListRefMC list)
//		SessionArray SessionListArray(SessionListRefMC list)					  // the elements, writable
//		void SessionListDelete(SessionListRef list)		// frees (never the caller's storage) and empties; usable with Deferred
//
// A list starts in its own storage from the allocator, or in the caller's (ListOf), and moves to the allocator when
// it no longer fits; with a nil allocator it reports memory.ErrFull instead.

typedef struct {
	usize Capacity;	 // starting room when there is no storage; 0: 4 elements
	usize GrowBy;	 // 0: double when full; otherwise grow by exactly this many elements
	usize Limit;	 // 0: no limit; otherwise never grow beyond this many elements
} ListOptions;

void cframeworkListNew(pointer list, usize listSize, AllocatorRef allocator, pointer storage, usize storageLength,
					usize elementSize, usize alignment, ListOptions options, AllocationSiteRefMC site);
[[nodiscard]] error cframeworkListAppend(pointer list, usize listSize, pointer value, usize valueSize, AllocationSiteRefMC site);

// appends `count` values; with `partial`, as many as fit when not all do. `appended` (may be nil) gets how many.
[[nodiscard]] error cframeworkListAppendMany(pointer list, usize listSize, pointer values, usize count, usize valueSize, bool partial,
										   usizeRef appended, AllocationSiteRefMC site);

void cframeworkListDelete(pointer list, AllocationSiteRefMC site);

// the built-in append, as Go's: `err = append(&sessions, session)`, or several values, `append(&ports, 22, 80, 443)`,
// all of them or none. nil, errors.OutOfMemory or memory.ErrFull; an ignored error does not compile, and nor does an
// array, which cannot grow. A call, not a block of statements, so that the compiler still sees the error ignored.
#define append(list, ...)                                                                                                         \
	cframeworkListAppendMany((list), sizeof(*(list)) + cframeworkMustBeList(list), cframeworkAppended(list, __VA_ARGS__),         \
							 sizeof(cframeworkAppended(list, __VA_ARGS__)) / sizeof(*(list)->Data), sizeof(*(list)->Data), false, \
							 nil, cframeworkAllocationHere)

// the values as a C array of the list's own element type: each is converted, or does not compile, as in an assignment
#define cframeworkAppended(list, ...) ((typeof(*(list)->Data)[]){__VA_ARGS__})

// 0, after a check the compiler makes; a statement expression inside sizeof is never run
#define cframeworkMustBeList(list)                                                                                        \
	(0 * sizeof(({                                                                                                        \
		 static_assert(sizeof(*(list)) == sizeof(cframeworkList), "append takes a list's address: an array cannot grow"); \
		 0;                                                                                                               \
	 })))

#define DefineArray(T)             \
	cframeworkDefineArrayTypes(T); \
	cframeworkDefineArrayFunctions(T)

// the functions for a built-in type other than byte, char and string, once per .c file that uses them (a header
// that did it would clash with the files including it). Not up front: eleven functions for each of thirteen types,
// in every file, would cost each compile 1.5 ms with GCC and 5 ms with clang, for nothing.
#define DefineArrayFunctions(T) cframeworkDefineArrayFunctions(T)

#define cframeworkDefineArrayFunctions(T)                                                                                                    \
	[[maybe_unused]] static inline T##Array T##ArrayNew(AllocatorRef allocator, usize count) {                                               \
		T* data = (T*)cframeworkAllocate(allocator, count, sizeof(T), alignof(T), cframeworkPackageSite(#T "ArrayNew"));                     \
		return (T##Array){data, data != nil ? count : 0};                                                                                    \
	}                                                                                                                                        \
	[[maybe_unused]] static inline void T##ArrayDelete(AllocatorRef allocator, T##Array* array) {                                            \
		cframeworkFree(allocator, (pointer)array->Data, array->Length, sizeof(T), alignof(T), cframeworkPackageSite(#T "ArrayDelete"));      \
		*array = (T##Array){};                                                                                                               \
	}                                                                                                                                        \
	[[maybe_unused]] static inline T##ArrayMC T##ArrayView(T##Array array) { return (T##ArrayMC){array.Data, array.Length}; }                \
	[[maybe_unused]] static inline usize T##ArrayCopy(T##Array to, T##ArrayMC from) {                                                        \
		usize count = to.Length < from.Length ? to.Length : from.Length;                                                                     \
		if (count > 0) {                                                                                                                     \
			memmove(to.Data, from.Data, count * sizeof(T));                                                                                  \
		}                                                                                                                                    \
		return count;                                                                                                                        \
	}                                                                                                                                        \
	[[maybe_unused]] static inline void T##ArrayMCDelete(AllocatorRef allocator, T##ArrayMC* array) {                                        \
		cframeworkFree(allocator, (pointer)array->Data, array->Length, sizeof(T), alignof(T), cframeworkPackageSite(#T "ArrayMCDelete"));    \
		*array = (T##ArrayMC){};                                                                                                             \
	}                                                                                                                                        \
	[[maybe_unused]] static inline T##List T##ListNew(AllocatorRef allocator, ListOptions options) {                                         \
		T##List list;                                                                                                                        \
		cframeworkListNew(&list, sizeof(list), allocator, nil, 0, sizeof(T), alignof(T), options, cframeworkPackageSite(#T "ListNew"));      \
		return list;                                                                                                                         \
	}                                                                                                                                        \
	[[maybe_unused]] static inline T##List T##ListOf(T##Array storage, AllocatorRef allocator, ListOptions options) {                        \
		T##List list;                                                                                                                        \
		cframeworkListNew(&list, sizeof(list), allocator, storage.Data, storage.Length, sizeof(T), alignof(T), options,                      \
					   cframeworkPackageSite(#T "ListOf"));                                                                                  \
		return list;                                                                                                                         \
	}                                                                                                                                        \
	[[nodiscard, maybe_unused]] static inline error T##ListAppendMany(T##List* list, T##ArrayMC values) {                                    \
		return cframeworkListAppendMany(list, sizeof(*list), (pointer)values.Data, values.Length, sizeof(T), false, nil,                     \
									 cframeworkPackageSite(#T "ListAppendMany"));                                                            \
	}                                                                                                                                        \
	[[maybe_unused]] static inline T##ArrayMC T##ListView(T##List const* list) { return (T##ArrayMC){list->Data, list->Length}; }            \
	[[maybe_unused]] static inline T##Array T##ListArray(T##List const* list) { return (T##Array){list->Data, list->Length}; }               \
	[[maybe_unused]] static inline void T##ListDelete(T##List* list) { cframeworkListDelete(list, cframeworkPackageSite(#T "ListDelete")); } \
	static_assert(true)

cframeworkDefineArrayFunctions(byte);
cframeworkDefineArrayFunctions(char);
cframeworkDefineArrayFunctions(string);

// ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~
// Arenas: allocation is a pointer bump; one call frees everything, and closes the OS resources it owns.
// An arena belongs to one thread.

typedef struct Arena Arena;
DefineRef(Arena);

ArenaRef cframework_memory_NewArena(AllocatorRef parent);	 // takes blocks from its parent; nil: out of memory
void cframework_memory_DeleteArena(ArenaRefRef arena);	 // runs the cleanups newest first, then gives every block back
AllocatorRef cframework_memory_ArenaAllocator(ArenaRef arena);

// objects that hold OS resources register their cleanup with the allocator they came from. With an allocator
// that frees in bulk the handle is set; otherwise it stays nil and the object must be deleted explicitly.
[[nodiscard]] error cframework_memory_AddCleanup(AllocatorRef allocator, CleanupCode cleanup, pointer object, pointerRef handle);
void cframework_memory_RemoveCleanup(AllocatorRef allocator, pointer handle);

// ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~
// The memory check (the debug allocator): guard bytes around every block, freed memory poisoned and held back,
// the place of every allocation and free, a leak report, and allocations that fail on request. `Main` gets one
// in Debug.

typedef struct MemoryCheck MemoryCheck;
DefineRef(MemoryCheck);

MemoryCheckRef cframework_memory_NewCheck(AllocatorRef parent);	 // nil: out of memory
void cframework_memory_DeleteCheck(MemoryCheckRefRef check);	 // gives everything still held back to the parent
AllocatorRef cframework_memory_CheckAllocator(MemoryCheckRef check);
usize cframework_memory_CheckReport(MemoryCheckRef check);					   // prints every block never freed; returns how many
void cframework_memory_CheckFailAllocation(MemoryCheckRef check, usize number);  // the number-th allocation from now fails (1: the next)

// ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~
// For the blocks whose calls wait (sockets, sleeping, channels, DNS): inside a task they suspend the task, not the
// thread. The task block installs these when its first task starts; until then, and in programs without tasks,
// nothing is installed and nothing of the task block is linked. They live here because every program has this block.

typedef struct {
	pointer (*current)(void);  // the task running on this thread, or nil: a plain thread, or a loop's own callbacks

	// suspends the current task until wake(task), `timeout` (unless `forever`) or the task's cancellation: nil,
	// errors.Timeout or errors.Cancelled. A wake that came first makes it return nil at once.
	error (*park)(Duration timeout, bool forever);
	void (*wake)(pointer task);	 // from any thread

	// the same, but only a wake ends it: for a wait that must not end early (work that holds the task's memory)
	void (*parkThrough)(void);

	// the same until a socket's handle is ready (eventloop.ReadyToRead or ReadyToWrite)
	error (*waitReady)(uintptr handle, uint8 wanted, Duration timeout, bool forever);

	pointer (*loop)(pointer task);	// the task's EventLoopRef, for blocks that start work on it (DNS)

	// for a block that puts the waiting task on a list of its own (a channel's): `leave(argument)` takes it off, should
	// the task be freed while it waits, when an arena closes its loop. nil `leave` when the wait is over.
	void (*leaving)(void (*leave)(pointer argument), pointer argument);
} cframeworkTaskHooks;

void cframeworkInstallTaskHooks(cframeworkTaskHooks const* hooks);
cframeworkTaskHooks const* cframeworkTaskHooksInstalled(void);  // nil before the first task

// the running task, or nil
static inline pointer cframeworkCurrentTask(void) {
	cframeworkTaskHooks const* hooks = cframeworkTaskHooksInstalled();
	return hooks != nil ? hooks->current() : nil;
}

// ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~
// The package: cframework_memory_<Name> above is called or read as memory.<Name>. The table is constant, so an
// optimised build calls the functions directly and folds the constants.

typedef struct {
	typeof(cframework_memory_System)* System;
	typeof(cframework_memory_NewArena)* NewArena;
	typeof(cframework_memory_DeleteArena)* DeleteArena;
	typeof(cframework_memory_ArenaAllocator)* ArenaAllocator;
	typeof(cframework_memory_AddCleanup)* AddCleanup cframeworkMustUse;
	typeof(cframework_memory_RemoveCleanup)* RemoveCleanup;
	typeof(cframework_memory_NewCheck)* NewCheck;
	typeof(cframework_memory_DeleteCheck)* DeleteCheck;
	typeof(cframework_memory_CheckAllocator)* CheckAllocator;
	typeof(cframework_memory_CheckReport)* CheckReport;
	typeof(cframework_memory_CheckFailAllocation)* CheckFailAllocation;
	error ErrFull;
} cframeworkMemoryPackage;

[[maybe_unused]] static cframeworkMemoryPackage const memory = {
	.System = cframework_memory_System,
	.NewArena = cframework_memory_NewArena,
	.DeleteArena = cframework_memory_DeleteArena,
	.ArenaAllocator = cframework_memory_ArenaAllocator,
	.AddCleanup = cframework_memory_AddCleanup,
	.RemoveCleanup = cframework_memory_RemoveCleanup,
	.NewCheck = cframework_memory_NewCheck,
	.DeleteCheck = cframework_memory_DeleteCheck,
	.CheckAllocator = cframework_memory_CheckAllocator,
	.CheckReport = cframework_memory_CheckReport,
	.CheckFailAllocation = cframework_memory_CheckFailAllocation,
	.ErrFull = &cframework_memory_ErrFull,
};

#endif
