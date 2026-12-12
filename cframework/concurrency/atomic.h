#ifndef cframework_concurrency_atomic_h
#define cframework_concurrency_atomic_h

//
// cframework/concurrency/atomic: values several threads touch without a lock.
// design.md section 12 ("Atomic"); under-the-hood.md section 5.
//
//		atomic.AddUint64(&worker->BytesSent, sent);			// any thread, no lock
//		atomic.StoreBool(&worker->Stopping, true);			// the owner asks the worker to stop
//		if (atomic.LoadBool(&worker->Stopping)) return nil;	// the worker checks and returns
//
// Plain values with zero value 0, embedded in structs, no allocator. The value is a private field, so a plain `+=`
// does not compile, and a plain integer passed to these calls does not compile either. Every operation is
// sequentially consistent, as in Go.
//

#include <cframework/types>

typedef struct {
	int32 value;
} AtomicInt32;
typedef struct {
	uint32 value;
} AtomicUint32;
typedef struct {
	int64 value __attribute__((aligned(8)));  // a misaligned 64-bit atomic is not atomic on 32-bit CPUs
} AtomicInt64;
typedef struct {
	uint64 value __attribute__((aligned(8)));
} AtomicUint64;
typedef struct {
	usize value;
} AtomicUsize;
typedef struct {
	bool value;
} AtomicBool;
typedef struct {
	pointer value;
} AtomicPointer;

DefineRef(AtomicInt32);
DefineRef(AtomicUint32);
DefineRef(AtomicInt64);
DefineRef(AtomicUint64);
DefineRef(AtomicUsize);
DefineRef(AtomicBool);
DefineRef(AtomicPointer);

// The compiler's __atomic builtins accept any size, so one set of macros below covers every type. A size the CPU cannot
// handle without a lock (64 bits on MIPS32 and 32-bit PowerPC), and every size under `cframework_test_fallbacks`, go
// to a small table of locks in the implementation instead. So cframework never needs GCC's libatomic.
#if !defined(cframework_test_fallbacks)
#define cframeworkAtomicBuiltins 1
#endif

#if !defined(cframeworkAtomicBuiltins) || __GCC_ATOMIC_BOOL_LOCK_FREE != 2 || __GCC_ATOMIC_INT_LOCK_FREE != 2 || \
	__GCC_ATOMIC_LLONG_LOCK_FREE != 2 || __GCC_ATOMIC_POINTER_LOCK_FREE != 2
#define cframeworkAtomicLocks 1  // the implementation compiles the table only when some size needs it
#endif

// the lock for an address, from a fixed table; held only around one read or write
void cframeworkAtomicLock(pointer address);
void cframeworkAtomicUnlock(pointer address);

#define cframeworkLockedLoad(atomic)                                                              \
	({                                                                                         \
		typeof(atomic) cframeworkAtomic = (atomic);                                           \
		cframeworkAtomicLock(&cframeworkAtomic->value);                                              \
		typeof(cframeworkAtomic->value) cframeworkAtomicValue = cframeworkAtomic->value;            \
		cframeworkAtomicUnlock(&cframeworkAtomic->value);                                            \
		cframeworkAtomicValue;                                                                    \
	})
#define cframeworkLockedStore(atomic, value_)                                                     \
	({                                                                                         \
		typeof(atomic) cframeworkAtomic = (atomic);                                           \
		typeof(cframeworkAtomic->value) cframeworkAtomicValue = (value_);                        \
		cframeworkAtomicLock(&cframeworkAtomic->value);                                              \
		cframeworkAtomic->value = cframeworkAtomicValue;                                             \
		cframeworkAtomicUnlock(&cframeworkAtomic->value);                                            \
		(void)0;                                                                               \
	})
#define cframeworkLockedAdd(atomic, delta)                                                        \
	({                                                                                         \
		typeof(atomic) cframeworkAtomic = (atomic);                                           \
		typeof(cframeworkAtomic->value) cframeworkAtomicDelta = (delta);                         \
		cframeworkAtomicLock(&cframeworkAtomic->value);                                              \
		typeof(cframeworkAtomic->value) cframeworkAtomicValue = cframeworkAtomic->value += cframeworkAtomicDelta; \
		cframeworkAtomicUnlock(&cframeworkAtomic->value);                                            \
		cframeworkAtomicValue;                                                                    \
	})
#define cframeworkLockedSwap(atomic, value_)                                                      \
	({                                                                                         \
		typeof(atomic) cframeworkAtomic = (atomic);                                           \
		typeof(cframeworkAtomic->value) cframeworkAtomicValue = (value_);                        \
		cframeworkAtomicLock(&cframeworkAtomic->value);                                              \
		typeof(cframeworkAtomic->value) cframeworkAtomicOld = cframeworkAtomic->value;              \
		cframeworkAtomic->value = cframeworkAtomicValue;                                             \
		cframeworkAtomicUnlock(&cframeworkAtomic->value);                                            \
		cframeworkAtomicOld;                                                                      \
	})
#define cframeworkLockedCompareAndSwap(atomic, expected, desired)                                 \
	({                                                                                         \
		typeof(atomic) cframeworkAtomic = (atomic);                                           \
		typeof(cframeworkAtomic->value) cframeworkAtomicExpected = (expected);                   \
		typeof(cframeworkAtomic->value) cframeworkAtomicDesired = (desired);                     \
		cframeworkAtomicLock(&cframeworkAtomic->value);                                              \
		bool cframeworkAtomicSwapped = cframeworkAtomic->value == cframeworkAtomicExpected;             \
		if (cframeworkAtomicSwapped) {                                                            \
			cframeworkAtomic->value = cframeworkAtomicDesired;                                       \
		}                                                                                      \
		cframeworkAtomicUnlock(&cframeworkAtomic->value);                                            \
		cframeworkAtomicSwapped;                                                                  \
	})

// the same five with the compiler's builtins
#define cframeworkBuiltinLoad(atomic)			 __atomic_load_n(&(atomic)->value, __ATOMIC_SEQ_CST)
#define cframeworkBuiltinStore(atomic, value_)	 __atomic_store_n(&(atomic)->value, (value_), __ATOMIC_SEQ_CST)
#define cframeworkBuiltinAdd(atomic, delta)	 __atomic_add_fetch(&(atomic)->value, (delta), __ATOMIC_SEQ_CST)
#define cframeworkBuiltinSwap(atomic, value_)	 __atomic_exchange_n(&(atomic)->value, (value_), __ATOMIC_SEQ_CST)
#define cframeworkBuiltinCompareAndSwap(atomic, expected, desired) \
	__atomic_compare_exchange_n(&(atomic)->value, &(expected), (desired), false, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST)

// Which of the two each width uses, decided by the preprocessor from what the compiler reports about the CPU, so
// each function below is one line of code and nothing else is compiled.
#if defined(cframeworkAtomicBuiltins) && __GCC_ATOMIC_BOOL_LOCK_FREE == 2
#define cframeworkAtomicBool(operation) cframeworkBuiltin##operation
#else
#define cframeworkAtomicBool(operation) cframeworkLocked##operation
#endif
#if defined(cframeworkAtomicBuiltins) && __GCC_ATOMIC_INT_LOCK_FREE == 2
#define cframeworkAtomic32(operation) cframeworkBuiltin##operation
#else
#define cframeworkAtomic32(operation) cframeworkLocked##operation
#endif
#if defined(cframeworkAtomicBuiltins) && __GCC_ATOMIC_LLONG_LOCK_FREE == 2
#define cframeworkAtomic64(operation) cframeworkBuiltin##operation
#else
#define cframeworkAtomic64(operation) cframeworkLocked##operation
#endif
#if defined(cframeworkAtomicBuiltins) && __GCC_ATOMIC_POINTER_LOCK_FREE == 2
#define cframeworkAtomicPointerSized(operation) cframeworkBuiltin##operation
#else
#define cframeworkAtomicPointerSized(operation) cframeworkLocked##operation
#endif

// ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~
// The operations, one per type as in Go: Add returns the new value, Swap the old one, CompareAndSwap whether it
// swapped. Booleans and pointers have no Add.

static inline int32 cframework_atomic_LoadInt32(AtomicInt32Ref address) { return cframeworkAtomic32(Load)(address); }
static inline void cframework_atomic_StoreInt32(AtomicInt32Ref address, int32 value) { cframeworkAtomic32(Store)(address, value); }
static inline int32 cframework_atomic_AddInt32(AtomicInt32Ref address, int32 delta) { return cframeworkAtomic32(Add)(address, delta); }
static inline int32 cframework_atomic_SwapInt32(AtomicInt32Ref address, int32 value) { return cframeworkAtomic32(Swap)(address, value); }
static inline bool cframework_atomic_CompareAndSwapInt32(AtomicInt32Ref address, int32 expected, int32 desired) {
	return cframeworkAtomic32(CompareAndSwap)(address, expected, desired);
}

static inline uint32 cframework_atomic_LoadUint32(AtomicUint32Ref address) { return cframeworkAtomic32(Load)(address); }
static inline void cframework_atomic_StoreUint32(AtomicUint32Ref address, uint32 value) { cframeworkAtomic32(Store)(address, value); }
static inline uint32 cframework_atomic_AddUint32(AtomicUint32Ref address, uint32 delta) { return cframeworkAtomic32(Add)(address, delta); }
static inline uint32 cframework_atomic_SwapUint32(AtomicUint32Ref address, uint32 value) { return cframeworkAtomic32(Swap)(address, value); }
static inline bool cframework_atomic_CompareAndSwapUint32(AtomicUint32Ref address, uint32 expected, uint32 desired) {
	return cframeworkAtomic32(CompareAndSwap)(address, expected, desired);
}

static inline int64 cframework_atomic_LoadInt64(AtomicInt64Ref address) { return cframeworkAtomic64(Load)(address); }
static inline void cframework_atomic_StoreInt64(AtomicInt64Ref address, int64 value) { cframeworkAtomic64(Store)(address, value); }
static inline int64 cframework_atomic_AddInt64(AtomicInt64Ref address, int64 delta) { return cframeworkAtomic64(Add)(address, delta); }
static inline int64 cframework_atomic_SwapInt64(AtomicInt64Ref address, int64 value) { return cframeworkAtomic64(Swap)(address, value); }
static inline bool cframework_atomic_CompareAndSwapInt64(AtomicInt64Ref address, int64 expected, int64 desired) {
	return cframeworkAtomic64(CompareAndSwap)(address, expected, desired);
}

static inline uint64 cframework_atomic_LoadUint64(AtomicUint64Ref address) { return cframeworkAtomic64(Load)(address); }
static inline void cframework_atomic_StoreUint64(AtomicUint64Ref address, uint64 value) { cframeworkAtomic64(Store)(address, value); }
static inline uint64 cframework_atomic_AddUint64(AtomicUint64Ref address, uint64 delta) { return cframeworkAtomic64(Add)(address, delta); }
static inline uint64 cframework_atomic_SwapUint64(AtomicUint64Ref address, uint64 value) { return cframeworkAtomic64(Swap)(address, value); }
static inline bool cframework_atomic_CompareAndSwapUint64(AtomicUint64Ref address, uint64 expected, uint64 desired) {
	return cframeworkAtomic64(CompareAndSwap)(address, expected, desired);
}

static inline usize cframework_atomic_LoadUsize(AtomicUsizeRef address) { return cframeworkAtomicPointerSized(Load)(address); }
static inline void cframework_atomic_StoreUsize(AtomicUsizeRef address, usize value) { cframeworkAtomicPointerSized(Store)(address, value); }
static inline usize cframework_atomic_AddUsize(AtomicUsizeRef address, usize delta) { return cframeworkAtomicPointerSized(Add)(address, delta); }
static inline usize cframework_atomic_SwapUsize(AtomicUsizeRef address, usize value) { return cframeworkAtomicPointerSized(Swap)(address, value); }
static inline bool cframework_atomic_CompareAndSwapUsize(AtomicUsizeRef address, usize expected, usize desired) {
	return cframeworkAtomicPointerSized(CompareAndSwap)(address, expected, desired);
}

static inline bool cframework_atomic_LoadBool(AtomicBoolRef address) { return cframeworkAtomicBool(Load)(address); }
static inline void cframework_atomic_StoreBool(AtomicBoolRef address, bool value) { cframeworkAtomicBool(Store)(address, value); }
static inline bool cframework_atomic_SwapBool(AtomicBoolRef address, bool value) { return cframeworkAtomicBool(Swap)(address, value); }
static inline bool cframework_atomic_CompareAndSwapBool(AtomicBoolRef address, bool expected, bool desired) {
	return cframeworkAtomicBool(CompareAndSwap)(address, expected, desired);
}

static inline pointer cframework_atomic_LoadPointer(AtomicPointerRef address) { return cframeworkAtomicPointerSized(Load)(address); }
static inline void cframework_atomic_StorePointer(AtomicPointerRef address, pointer value) { cframeworkAtomicPointerSized(Store)(address, value); }
static inline pointer cframework_atomic_SwapPointer(AtomicPointerRef address, pointer value) { return cframeworkAtomicPointerSized(Swap)(address, value); }
static inline bool cframework_atomic_CompareAndSwapPointer(AtomicPointerRef address, pointer expected, pointer desired) {
	return cframeworkAtomicPointerSized(CompareAndSwap)(address, expected, desired);
}

// ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~
// The package: cframework_atomic_<Name> above is called or read as atomic.<Name>. The table is constant, so an
// optimised build calls the functions directly and folds the constants.

typedef struct {
	typeof(cframework_atomic_LoadInt32)* LoadInt32;
	typeof(cframework_atomic_StoreInt32)* StoreInt32;
	typeof(cframework_atomic_AddInt32)* AddInt32;
	typeof(cframework_atomic_SwapInt32)* SwapInt32;
	typeof(cframework_atomic_CompareAndSwapInt32)* CompareAndSwapInt32;
	typeof(cframework_atomic_LoadUint32)* LoadUint32;
	typeof(cframework_atomic_StoreUint32)* StoreUint32;
	typeof(cframework_atomic_AddUint32)* AddUint32;
	typeof(cframework_atomic_SwapUint32)* SwapUint32;
	typeof(cframework_atomic_CompareAndSwapUint32)* CompareAndSwapUint32;
	typeof(cframework_atomic_LoadInt64)* LoadInt64;
	typeof(cframework_atomic_StoreInt64)* StoreInt64;
	typeof(cframework_atomic_AddInt64)* AddInt64;
	typeof(cframework_atomic_SwapInt64)* SwapInt64;
	typeof(cframework_atomic_CompareAndSwapInt64)* CompareAndSwapInt64;
	typeof(cframework_atomic_LoadUint64)* LoadUint64;
	typeof(cframework_atomic_StoreUint64)* StoreUint64;
	typeof(cframework_atomic_AddUint64)* AddUint64;
	typeof(cframework_atomic_SwapUint64)* SwapUint64;
	typeof(cframework_atomic_CompareAndSwapUint64)* CompareAndSwapUint64;
	typeof(cframework_atomic_LoadUsize)* LoadUsize;
	typeof(cframework_atomic_StoreUsize)* StoreUsize;
	typeof(cframework_atomic_AddUsize)* AddUsize;
	typeof(cframework_atomic_SwapUsize)* SwapUsize;
	typeof(cframework_atomic_CompareAndSwapUsize)* CompareAndSwapUsize;
	typeof(cframework_atomic_LoadBool)* LoadBool;
	typeof(cframework_atomic_StoreBool)* StoreBool;
	typeof(cframework_atomic_SwapBool)* SwapBool;
	typeof(cframework_atomic_CompareAndSwapBool)* CompareAndSwapBool;
	typeof(cframework_atomic_LoadPointer)* LoadPointer;
	typeof(cframework_atomic_StorePointer)* StorePointer;
	typeof(cframework_atomic_SwapPointer)* SwapPointer;
	typeof(cframework_atomic_CompareAndSwapPointer)* CompareAndSwapPointer;
} cframeworkAtomicPackage;

[[maybe_unused]] static cframeworkAtomicPackage const atomic = {
	.LoadInt32 = cframework_atomic_LoadInt32,
	.StoreInt32 = cframework_atomic_StoreInt32,
	.AddInt32 = cframework_atomic_AddInt32,
	.SwapInt32 = cframework_atomic_SwapInt32,
	.CompareAndSwapInt32 = cframework_atomic_CompareAndSwapInt32,
	.LoadUint32 = cframework_atomic_LoadUint32,
	.StoreUint32 = cframework_atomic_StoreUint32,
	.AddUint32 = cframework_atomic_AddUint32,
	.SwapUint32 = cframework_atomic_SwapUint32,
	.CompareAndSwapUint32 = cframework_atomic_CompareAndSwapUint32,
	.LoadInt64 = cframework_atomic_LoadInt64,
	.StoreInt64 = cframework_atomic_StoreInt64,
	.AddInt64 = cframework_atomic_AddInt64,
	.SwapInt64 = cframework_atomic_SwapInt64,
	.CompareAndSwapInt64 = cframework_atomic_CompareAndSwapInt64,
	.LoadUint64 = cframework_atomic_LoadUint64,
	.StoreUint64 = cframework_atomic_StoreUint64,
	.AddUint64 = cframework_atomic_AddUint64,
	.SwapUint64 = cframework_atomic_SwapUint64,
	.CompareAndSwapUint64 = cframework_atomic_CompareAndSwapUint64,
	.LoadUsize = cframework_atomic_LoadUsize,
	.StoreUsize = cframework_atomic_StoreUsize,
	.AddUsize = cframework_atomic_AddUsize,
	.SwapUsize = cframework_atomic_SwapUsize,
	.CompareAndSwapUsize = cframework_atomic_CompareAndSwapUsize,
	.LoadBool = cframework_atomic_LoadBool,
	.StoreBool = cframework_atomic_StoreBool,
	.SwapBool = cframework_atomic_SwapBool,
	.CompareAndSwapBool = cframework_atomic_CompareAndSwapBool,
	.LoadPointer = cframework_atomic_LoadPointer,
	.StorePointer = cframework_atomic_StorePointer,
	.SwapPointer = cframework_atomic_SwapPointer,
	.CompareAndSwapPointer = cframework_atomic_CompareAndSwapPointer,
};

#endif
