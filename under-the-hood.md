# cframework under the hood

Every place where cframework hides a platform or compiler detail from the code that uses it: what you write,
what happens underneath on each platform and compiler, and why.

This is the companion to [design.md](design.md), which says *what* cframework offers. This document says *how*.
A new hidden detail is not finished until it is listed here.

Status: what the readme lists as ready is implemented as described here, on unix and Windows; entries marked
*planned* are decided in direction but not yet written.

## How hiding works

- **Platform**: the build system passes `cframework_os_*`, `cframework_arch_*` and the other defines, and compiles
  only the implementation files whose names match the target (`thread_unix.c`, `thread_windows.c`).
  Each file also checks its own define. Application code never sees either.
- **Compiler**: inside an implementation file, a feature is used when the compiler has it, with a fallback
  when it does not (section 7). Application code is the same C23 on every compiler.
- **Internal names**: names that start with `cframework` (`cframeworkPanicIndex`, `cframeworkCheckIndex`) are what the
  macros expand to. Application code never uses them.
- **Testing the hidden paths**: defining `cframework_test_fallbacks` forces every fallback, so the tests run both
  paths on modern compilers. A fallback that never runs would quietly break.

## 1. The vocabulary (`cframework/types`)

| You write | Underneath | Why |
|---|---|---|
| `bool`, `true`, `false` | C23's keywords | |
| `nil` | `((void*)0)` | |
| `int8` … `uint64`, `byte` | the `<stdint.h>` types | |
| `usize`, `isize` | `size_t`, `ptrdiff_t` | the same size as `sizeof`, `memcpy` and every libc length, so nothing converts |
| `Duration` | `int64` nanoseconds; `Millisecond` and friends are plain multiples | one unit everywhere, as in Go |

### Arrays

| You write | Underneath | Why |
|---|---|---|
| `xArrayMM`, `xArrayMC` | two struct types: `{ x* Data; usize Length; }` and `{ x const* Data; usize Length; }` | the second letter changes a field's type, so it needs its own struct |
| `xArrayCM`, `xArrayCC` | `typedef xArrayMM const xArrayCM;` and `typedef xArrayMC const xArrayCC;` | the first letter is `const` on the whole value; the compiler enforces it |
| `DefineArray(Session)` | token pasting builds `SessionArrayMM` … `SessionArray`, `SessionList`, and the functions, `SessionArrayNew` … `SessionListDelete`; `types.h` makes the built-in types' types; `memory.h` has the functions of `byte`, `char` and `string`, and `DefineArrayFunctions(uint32)` writes another built-in type's | pasting cannot change capitals, which is why the element comes first in every name |
| the generated functions | `static inline`, eleven per type, each a thin layer over one of cframework's own functions (`cframeworkAllocate`, `cframeworkListAppendMany`) | the compiler checks every argument's type; a function the program never calls is not compiled into it, at any optimisation level, because unused `inline` functions are never emitted (a plain `static` one is, at `-O0`, which made a Debug brick six times bigger in a first try) |
| `uint32ArrayNew(allocator, 8)` | the allocator is called with `sizeof(uint32)` and `8`; the multiplication is checked for overflow; out of memory gives an empty array | |
| `DefineRef(Session)` | six `typedef`s: `SessionRefMM` (`Session*`) … `SessionRefCC` (`Session const* const`), `SessionRef`, `SessionRefRef` | |
| `NewArrayOf(byte, storage)` | `{ storage, sizeof(storage) / sizeof(storage[0]) }`; a compile error if `storage` is a pointer rather than an array, checked with `__builtin_types_compatible_p` | the length is worked out at compile time, and a pointer would make it silently wrong |
| `len(s)` | `(s).Length` | |
| `at(s, i)` | `*({ auto a = (s); usize i = (i); check i against a.Length; a.Data + i; })`: a statement expression that copies the array (two words; a list's copy is folded away), checks, and gives the element's address, which `*` turns into the element | the result is the element itself, so it reads, is assigned to, takes `&` or reaches a field; its type comes from `Data`, so a read-only array's element is read-only; each argument is worked out once |
| `part(s, from, to)` | the same copy, a `static_assert` that it is not a list (a list's size is `cframeworkList`'s), the range check, then `Data += from` and `Length = to - from` on the copy | the copy has the input's type, so a read-only array's part is read-only, and changing two fields of a copy needs no positional initializer, which would have to know the type's fields |
| `append(&list, v...)` | `cframeworkListAppendMany(list, sizeof(*list), (typeof(*list->Data)[]){v...}, count, ...)`: the values as a C array of the list's element type, counted with `sizeof`; a `static_assert` that it is a list, inside a `sizeof` so that it costs nothing at run time | a plain call, not a statement expression: inside one, the compiler no longer sees that the `[[nodiscard]]` result was dropped; each value converts as in an initializer, so a wrong type fails to compile, and the values in a `...` keep the commas of `(Point){1, 2}` |
| an index or range out of bounds | `cframeworkPanicIndex` or `cframeworkPanicRange` get `__FILE__`, `__LINE__` and `__func__` from the macro, which expands in the program's own code | the place is the program's line, as `Ensure` gives, in every mode; a function could only give its caller's return address |
| `byteArrayView(a)` | a new `byteArrayMC` built from `a.Data` and `a.Length` | `MM` and `MC` are different struct types, and C has no automatic conversion between them |
| `byteArrayCopy(destination, source)` | `memmove` of the smaller of the two lengths | `memmove`, so overlapping parts of the same buffer copy correctly |
| `xList` | `{ x* Data; usize Length; usize Capacity; cframeworkListState state; }`: the private part (allocator, caller's storage, element size and alignment, `GrowBy`, `Limit`, full) is one struct shared by every list; a compile-time check confirms every list has the layout of `cframeworkList` | one implementation of growing serves every list type |
| the list functions | reach a list's fields by `memcpy` into and out of a `cframeworkList`, never by casting one struct type to another | reading one struct type through another is undefined behaviour in C; `memcpy` is allowed for any type |
| `Deferred(SessionListDelete)` | the generated delete takes `SessionList*`, which is what a cleanup is called with | |
| an append to a full list | grows by `GrowBy` elements, or doubles when it is 0: new storage from the list's allocator, a copy, the old storage freed (never the caller's own storage) | doubling keeps appending cheap on average; a fixed step keeps the peak small |
| `Limit` reached, or storage full with no allocator | the append does nothing and the list or builder reports full | bounded growth for outside input |
| `TArrayRef`, `TListRef` | `DefineArray(T)` ends with `DefineRef(T##Array)` and `DefineRef(T##List)`; the byte aliases get theirs too | out-parameters of array and list type need no typedef of their own in each block |

### Strings

| You write | Underneath | Why |
|---|---|---|
| `string` | `{ char const* Data; usize Length; }` | |
| `NewStringOf("remote")` | `{ "remote", sizeof("remote") - 1 }`; a compile error for a pointer, as for `NewArrayOf`; a plain-braces form of the same initializer is used inside records defined at compile time | the length is known at compile time; no `strlen` at run time |
| `NewCString(allocator, s)` | allocates `Length + 1` bytes, copies, adds `\0`; empty text still gets its one byte, so `Data` is `nil` only when out of memory | for the rare direct call into a C API |
| `DeleteCString(allocator, &copy)` | frees `Length + 1` bytes | `charArrayDelete` would free only `Length` bytes, and the memory check would report the wrong size |
| passing a `string` to a cframework function that calls the OS | *planned*: a terminated copy in a small stack buffer when it fits, otherwise from the allocator | the OS wants `\0`; views inside other strings do not have one |
| any string reaching a Windows API | converted from UTF-8 to UTF-16 inside the implementation | Windows' own APIs are UTF-16 |
| `strings.HasPrefix`, `strings.HasSuffix`, `strings.TrimSpace`, `strings.Index`, `strings.Contains`, `strings.Cut` | `static inline` in `types.h`; `strings.Cut` finds the separator with `memchr`; every result is a view into the text it was given | free, and no allocation |

### Building text

| You write | Underneath | Why |
|---|---|---|
| `StringBuilder` | a char list (`Data`, `Length`, `Capacity`, allocator) plus a "full" flag | |
| an append that does not fit and cannot grow | copies what still fits (up to the `Limit`, or to the end of storage that cannot grow), then sets the flag; every later append does nothing | checked once, at the end; text in a fixed buffer keeps as much as fits |
| `strings.NewBuilderOf(storage, allocator, …)` outgrowing its storage | copies the text into memory from the allocator and continues there; the caller's storage is left alone | most text never allocates, long text still works |
| `strings.AppendFormat(&b, "…{}…", FormatUint(port))` | a variadic macro turns the arguments into an array of typed values (`(FormatValue[]){ … }`), counts them with `sizeof`, and passes the array and the count to one function | the compiler checks each value's type; none of `printf`'s unchecked variadic arguments |
| a placeholder count that does not match, or a lone brace | the format is scanned first, and the formatter panics before writing anything | a programmer mistake, and the builder is not left with half a message |
| a format with no values | an empty `(FormatValue[]){}` and an empty `__VA_ARGS__`, both GCC/clang extensions (standard in C23) | `strings.AppendFormat(&b, "plain text")` just works |
| `FormatDuration` | a line-by-line port of Go's `time.Duration.String`; `µs` is written as UTF-8 | the same text Go programs print, tested against Go's own cases |
| `chrono.ParseDuration` | a line-by-line port of Go's `time.ParseDuration`, including `µs` and `μs`, fractions of hours exact to the nanosecond through `float64`, and the same overflow limits | `--timeout 1h30m` means exactly what it means to a Go program; tested against Go's own cases |
| `strings.Append(&b, (string){data, 1})` | the text is the macro's variable-length last argument | the preprocessor would split a compound literal at its comma |
| integers | cframework's own conversion | small, fast, not affected by the locale |
| floats | the C library's `snprintf` into a small buffer; cframework never changes the locale, so the decimal point is always `.` | correct float printing is hard, and the C library already does it |
| another block's wrapper, such as `FormatTime` | a format value of the custom kind: the block's own function, and a number or pointer for it; the formatter calls that function | the strings block need not know about times, addresses or anything else that wants formatting |

### Time

| You write | Underneath | Why |
|---|---|---|
| `Instant`, `Time` | structs of one `int64`: nanoseconds since an arbitrary start, or since 1970 in UTC | the compiler keeps them apart, and apart from `Duration` |
| `chrono.Now()` | `clock_gettime(CLOCK_MONOTONIC)` on unix; `QueryPerformanceCounter` on Windows, converted as whole seconds and the rest, so the multiplication never overflows | never jumps when the system time changes; like Go's monotonic clock, it does not count time the machine is suspended |
| `chrono.WallNow()` | `clock_gettime(CLOCK_REALTIME)` on unix; `GetSystemTimePreciseAsFileTime` on Windows (100-nanosecond steps since 1601) | |
| `chrono.Sleep(duration)` on Windows | a high-resolution waitable timer (Windows 10 1803), or `SleepEx` in whole milliseconds rounded up without it | Windows' own `Sleep` rounds to the system tick, often 15.6 ms |
| `chrono.Add`, `chrono.Since`, `chrono.Until` | `static inline`, held at the ends of `int64` instead of overflowing | a deadline of "forever" (`int64Max`) stays in the future instead of wrapping into the past |
| `chrono.Sleep(duration)` | `nanosleep` at most a day at a time, resumed after a signal wakes it | the seconds always fit a 32-bit `time_t` |
| `FormatTime(time)` | RFC 3339 with nine decimals; the date from Howard Hinnant's `civil_from_days` | exact for every date an `int64` of nanoseconds reaches (1677 to 2262) on every platform; no `gmtime`, so no `time_t` limits and no shared buffer |
| the unix implementation | asks for `_POSIX_C_SOURCE 200809L` before any system header | the build is strict C23, which hides POSIX functions otherwise |

### Errors

| You write | Underneath | Why |
|---|---|---|
| `error` | a pointer to a constant record holding the error's `Text` | |
| `DefineError(errors.Timeout, "timeout")` | the header declares the record `extern`; exactly one `.c` file defines it | if a header defined it, every file including that header would get its own copy, and `err == errors.Timeout` would stop working |
| the common errors | defined once in the runtime's `errors.c` | |
| named OS errors (`errors.NotFound`, `net.ErrConnectionRefused`, …) | each I/O block's implementation maps `errno` values and Windows error codes to the portable names | the error itself says what happened, on every OS |
| `errors.System` | the OS's own code (`errno`, `GetLastError`) kept per thread, or per task inside a task | log lines can say exactly what the OS said; never used for program logic |
| `Problem` | a fixed-size buffer inside the struct; `ProblemText` returns a view of it; longer text is cut at the buffer's end | no allocation, so it works when memory has run out |

## 2. Checks

| You write | Underneath | Why |
|---|---|---|
| `Ensure(condition)` | Debug and ReleaseSafe: if the condition is false, the runtime's `cframeworkPanicEnsure` with its text, file, line and function; ReleaseFast and ReleaseSmall: `(void)(false && (condition))`, which never runs but is still compiled | one define (`cframework_mode_*`), read by one header; in the fast modes, names used only in a check do not become "unused" warnings |
| `static_assert(condition)` | C23's own keyword, inside functions too | |
| `Panic("message")` | the runtime's `cframeworkPanic` with the message, file, line and function: writes them to stderr, then `abort()`; marked `__attribute__((noreturn, cold))` | the compiler knows nothing runs after it and keeps the panic path out of the hot code |
| functions returning `error` | `__attribute__((warn_unused_result))` | ignoring an error is a compiler warning, and compiler warnings are errors |
| pointer parameters that must not be `nil` | `Ensure(parameter != nil)` in the function; no `__attribute__((nonnull))` | GCC treats that attribute as a promise inside the function too and may delete the function's own `nil` checks |

## 3. Program entry

| You write | Underneath | Why |
|---|---|---|
| `error Main()` | cframework's runtime provides `main` (`main_unix.c`, `main_windows.c`), sets up, calls `Main`, and cleans up | |
| `runtime.Allocator()`, `os.Args()` | two file-static values that `main` sets before it calls `Main` and clears once `Main` returns; read without a lock, since every other thread starts after they are set | `Main` has no parameters to name or mark unused |
| the same in unit tests | the testing block, which stands in for the runtime, gives the system allocator (each test makes its own memory check) and the test program's own `argv` | |
| `Main` returning `errors.Usage` | exit status 2, nothing printed: the command line block has said what was wrong | |
| `os.Args()` on unix | views of the bytes `argv` already points to; each length worked out once | nothing is copied |
| `os.Args()` on Windows | `GetCommandLineW`, `CommandLineToArgvW`, then UTF-16 to UTF-8 with `WideCharToMultiByte` | plain `argv` loses every character outside the local code page |
| `runtime.Allocator()` | the debug allocator in Debug, the system allocator otherwise | leak tracking without changing application code |
| the value `Main` returns | `nil` exits with 0; an error prints `error: <Text>` to stderr and exits with 1; a command-line usage error exits with 2 | |
| program end in Debug | the memory check's leak report: `leak: 8 bytes allocated at reports-leaks.c:8 in Main`; the exit status stays what `Main` decided | |
| a panic | `panic: <what>` and `  <file>:<line> in <function>` written to stderr with `fwrite` and cframework's own number formatting, after flushing stdout; then `abort()`, so the exit status is 134 (128 + SIGABRT) | no allocation and no formatting library: a panic has to work when memory has run out |
| library builds (Android, iOS) | *planned*: cframework's `main` is left out; the library's exported functions set up | the host application owns `main` |

## 4. Memory

| You write | Underneath | Why |
|---|---|---|
| `memory.System()` | `calloc` and `free`; `count * size` checked for overflow before the call; a size of 0 gives `nil` without being a failure; alignments beyond what `calloc` guarantees get extra room, with `calloc`'s own pointer kept just before the aligned block | `calloc` gives zeroed memory, and fresh pages from the OS are zero already, so it often costs nothing |
| `NewValue(allocator, Session)` | the allocator is called with `sizeof(Session)`; the memory is zeroed | |
| every `Delete…` | passes `Free` the size it already knows | arenas and pools need no header per allocation; the debug allocator checks the size |
| `Resize` on the system allocator | only shrinking succeeds, and the memory simply stays at its old size, which `free` handles | libc has no "grow in place" |
| allocation sites | in Debug, the macros pass `__FILE__`, `__LINE__` and `__func__`; otherwise `nil` | no cost outside Debug |
| arenas | in Debug, an arena records the address of a `__thread` variable when it is made; every call compares it with the calling thread's, and a different one panics ("an arena used from a thread other than the one that made it"). The address differs on every thread and costs one comparison. Pools and fixed buffers will do the same. | arenas are single-owner by design, which keeps them cheap |
| the debug allocator, shared by threads | a spinlock built from the compiler's builtins (`__atomic` exchange, or `__sync_lock_test_and_set` where those are missing), so the memory block needs no thread library. It guards only the bookkeeping: never held while the parent allocates or frees, nor while memory is poisoned or checked, and let go before a panic so a program that catches panics (the tests) can go on | it is `Main`'s allocator in Debug, so every thread allocates through it |
| `Deferred(os, Close) FileRef file = nil;` | `__attribute__((cleanup(DeleteFile)))` on the variable: GCC 3.3+ and clang call `os.Close(&file)` at every exit of its scope | the existing `Delete` functions are the cleanups; no wrappers |
| `Take(&ref)` | a macro: copies the value, sets the variable to `nil`, gives back the copy | the cleanup then finds `nil` and does nothing |
| an arena | memory handed out by moving a pointer through blocks taken from its parent: the first block is 4 KB, each next one twice the size up to 64 KB, or as large as an allocation needs; only the most recent allocation can be freed or grown in place; cleanup entries live in the arena itself | allocation is a pointer bump |
| `memory.DeleteArena(&arena)` | runs the registered cleanups newest first (closing OS resources), then gives the blocks back | one call ends a session, sockets included |
| deleting an object before its arena | its cleanup is removed from the arena's list | nothing is closed twice |
| objects with their own constructor | remember their allocator in their private record | `threads.Delete(&thread)` needs no allocator |
| the pool allocator | *planned*: fixed-size blocks on a free list | constant time, no fragmentation |
| the fixed-buffer allocator | *planned*: memory carved from a static array | no heap at all |
| the debug allocator (the memory check) | each block is `[ header | 16 guard bytes 0xFD | memory | 16 guard bytes 0xFD ]`; a free checks the header ("freed twice", "did not hand out"), the size and alignment ("freed with the wrong size") and both guards ("written before the start", "written past the end"), then fills the memory with 0xDD and holds the block back; the 64 most recent frees are held, and when one goes back to the parent the 0xDD is checked again ("use after free"); `Resize` always says no, so a growing list moves and its old storage is checked the same way; every block records where it was allocated and freed; `memory.CheckFailAllocation` makes a chosen allocation fail | overflows, use-after-free and leaks are found in Debug, and out-of-memory paths can be tested |

## 5. Concurrency

### Thread

| Platform | Underneath |
|---|---|
| unix | `pthread_create`. `StackSize` is the usable stack: raised to `PTHREAD_STACK_MIN` (a run-time value in glibc 2.34 and later) and rounded up to the page size. glibc places the static thread-local storage of the program and its libraries, and the guard page, inside the size it is given, and refuses a thread when they do not fit; musl adds them on top. So on glibc cframework adds them itself, measured with `dl_iterate_phdr`. Without that, a program with much thread-local storage cannot start a thread with a small stack: zig's Debug runtime alone has 256 KB. The name is set from inside the new thread with `pthread_setname_np`, because macOS can only name the calling thread; Linux keeps 15 bytes of a name. The FreeBSD name call is not wired up yet. |
| Windows | `_beginthreadex`, not `CreateThread`, so the C runtime is set up for the thread. The name is set with `SetThreadDescription`, looked up at run time because Windows 10 before version 1607 does not have it. |

`threads.New` returns `nil` when the OS refuses to start another thread (`EAGAIN`) or memory runs out.

| What | Underneath | Why |
|---|---|---|
| a thread from an arena | the thread record registers a cleanup that waits for the thread, before the thread starts; if starting fails, the cleanup is removed again | deleting the arena waits for the thread before its memory goes |
| `threads.Wait` twice | the first call joins; the record keeps the result for later calls | pthread can join a thread only once |
| `threads.Delete` | joins if nobody has, removes the cleanup, frees the record with the allocator it remembers | |

### Mutex, Guarded, Condition, Once

| What | unix | Windows |
|---|---|---|
| Mutex | `pthread_mutex_t`; in Debug the error-checking type, which reports locking twice (`EDEADLK`) and unlocking a mutex the thread does not hold (`EPERM`); both become panics. Deleting tries the lock first whenever checks are on: destroying a locked pthread mutex is undefined behaviour, and the check costs one try-lock. | SRW lock, smaller and faster than a critical section; it checks nothing itself, so Debug records the owning thread's id (an atomic) to make the same checks and panics; deleting tries the lock first, as on unix |
| Guarded | `[ Guarded | padding to 64 bytes | the data ]`, one allocation; the data starts on a cache line, since `locks.NewGuarded` is given only the size. `locks.UnlockGuarded` takes the address of the caller's variable as a `pointer`, reads it and sets it to `nil` with `memcpy` (no pointer type is read as another), and checks it held this Guarded's data | same |
| Condition | `pthread_cond_t` set to `CLOCK_MONOTONIC` with `pthread_condattr_setclock`; macOS and iOS have no `setclock`, so they use `pthread_cond_timedwait_relative_np`. A timed wait lasts at most a day; a longer timeout ends early as a spurious wake-up (`nil`), so the deadline's seconds fit a 32-bit `time_t`. In Debug, waiting without holding the mutex panics (the error-checking mutex makes the wait return `EPERM`). | `CONDITION_VARIABLE` with `SleepConditionVariableSRW`, timeouts in whole milliseconds rounded up; Debug hands the lock's owner over around the wait |
| Once | an atomic state (not run, running, done) with waiters on one process-wide pthread mutex and condition inside the implementation; the first caller runs the code outside the lock. `pthread_once_t` is not used: its initial value is not zero on macOS, and a `Once` must work as a zero-filled variable. Calling `locks.RunOnce` on the same `Once` from inside its own code waits forever. | the same state machine as unix, on a static SRW lock and condition variable (both start as zero); `INIT_ONCE` would not fit cframework's `Once`, whose fields every platform shares |
| every object | registers a cleanup with its allocator | on some systems (FreeBSD) a pthread object owns memory of its own, which an arena must give back |

### Atomic

| You write | Underneath | Why |
|---|---|---|
| `AtomicInt32`, `AtomicUint64`, … | a struct with the value in a private field | a plain `+=` does not compile |
| `atomic.AddUint64(&a, 1)` and the rest | a `static inline` function per operation and type, each one line over an internal macro per operation; the macros use the compiler's builtins, which accept any size | the compiler checks the type at each call; the table folds, so a call is the builtin itself |
| `AtomicInt64`, `AtomicUint64` | aligned to 8 bytes | a misaligned 64-bit atomic is not atomic on 32-bit CPUs |
| every operation | sequentially consistent | one ordering, as in Go |

| Toolchain / CPU | Backend |
|---|---|
| GCC 4.7+, clang | `__atomic` builtins |
| older GCC, and `cframework_test_fallbacks` | a table of 64 pthread mutexes in the implementation, picked by address, so unrelated atomics rarely share one; statically initialized, so they work from the first call |
| a size the CPU cannot handle without a lock: 64 bits on MIPS32 and 32-bit PowerPC | the same lock table, for that size only. Each width's functions are chosen by the preprocessor, from the compiler's `__GCC_ATOMIC_…_LOCK_FREE` values: builtins or the lock table, never both compiled. The compiler would otherwise call GCC's `libatomic`, a library the build system would have to know to link, and clang warns about every such call. The table is compiled only on targets that need it. |

GCC 4.1 – 4.6 have `__sync` builtins, but no atomic load or store and no exchange that is not an acquire barrier;
a backend for them would be a third copy of every macro for toolchains from 2011 and earlier, so they use the lock
table instead.

### Channel

| You write | Underneath |
|---|---|
| `DefineChannel(Lookup)` | `static inline` functions, `LookupChannelNew` … `LookupChannelRunOn`, that pass `sizeof(Lookup)` to cframework's untyped channel functions |
| `LookupChannelNew(allocator, 16)` | one allocation with the channel and a ring of 16 references after it, plus a mutex and two conditions from the sync block; the size of `Lookup` is recorded. Portable: one file for every platform. |
| `LookupChannelSend(channel, &lookup)` | takes `Lookup**`; the reference is copied into the ring with `memcpy`, then the variable is set to `nil` the same way, so no pointer type is ever read as another |
| `LookupChannelReceive(channel, &lookup)` | the reference is copied out into the variable, or `nil` on an error |
| anything but the address of a `LookupRef` variable | does not compile: a number, an array or a constant reference is the wrong pointer type |
| a channel made for another type | a panic whenever checks are on: the recorded size is compared with the type's |
| capacity 0 | a ring of one: the sender puts its message in, then waits until a count of taken messages passes its own; a sender whose time runs out first takes its message back. A sender that only tries succeeds when a receiver is already waiting, which is then bound to take the message, as in Go. |
| waking | a send signals one waiting receiver and a receive one waiting sender; with capacity 0 a receive wakes every waiting sender, since one of them waits for that very take; closing wakes everyone |
| `channels.Delete` | whenever checks are on, panics if messages are left or a thread is still inside a wait (it counts them) |
| inside a task | the wait suspends the task, not the thread: see "Task" |

### EventLoop

| What | Underneath | Why |
|---|---|---|
| waiting for sockets | epoll on Linux and Android; kqueue on macOS, iOS and FreeBSD; poll on other unix, and on Linux when `cframework_test_fallbacks` is set, so the matrix runs it | |
| a watch on unix | told to the OS once, when made; changing what it wants only switches it (`epoll_ctl` MOD; kqueue's enable and disable of both filters, added disabled at the start) | switching needs no memory, so `net.ChangeWatch` cannot fail |
| a watch that wants nothing (epoll) | kept registered as edge-triggered with no events | an idle socket's hang-up or error is reported once, not at every wait, which would spin the loop |
| Windows | each watch sends the AFD driver (opened as `\Device\Afd\cframework`) a poll request (`IOCTL_AFD_POLL`) for its socket's base handle (`SIO_BASE_HANDLE`, beneath layered providers); the answers come on one completion port. A poll is answered once, so the loop asks again before each wait while the watch wants something: level-triggered, as on unix. | the kernel interface Rust's mio and wepoll use; no limit on sockets, failed connections reported |
| deleting a watch with a poll out (Windows) | the poll is cancelled (`NtCancelIoFileEx`), and the record freed only when the cancellation comes back; `eventloop.Delete` waits for every one | the OS writes the answer into the record |
| waking a loop from another thread | eventfd on Linux, a pipe on other unix, a completion posted to the port on Windows; a flag makes many wake-ups one write | |
| Linux before 2.6.27 (device SDKs from before 2009) | `epoll_create` when `epoll_create1` is missing, a pipe when `eventfd` with flags is, `pipe` and `fcntl` when `pipe2` is; musl covers the rest (`socket` and `accept4` flags) | a static musl binary may meet a kernel older than its headers |
| channel watches | the channel calls the watch on every send and on closing, under its lock; the watch marks the loop and wakes it. The loop takes messages with a zero-timeout receive. | the channel stays a plain mutex, two conditions and a ring; the loop never blocks on it |
| timers | a binary heap by deadline, ties to the older; a timer that has run moves behind every waiting one but stays in the heap | `eventloop.ResetTimer` never needs memory, so it cannot fail |
| timer accuracy | unix: epoll's and poll's millisecond timeouts, rounded up; kqueue's nanoseconds. Windows: the completion port's milliseconds, which follow the system tick (about 15.6 ms), so a timer can run up to a tick late, never early | |
| signals on unix | one pipe for the process, made when signals are first watched and kept; the handler (`sigaction`, `SA_RESTART`) writes the signal's number into it and does nothing else. The loop that owns the signals reads the pipe. Nothing is blocked, and the disposition before is saved and put back after the last watch. | a handler may only do what is async-signal-safe; a blocked mask would be inherited by programs started later and would keep SIGTERM from ending programs without a loop |
| signals on Windows | one console handler (`SetConsoleCtrlHandler`) for the life of the process, posting to the owning loop; when no watch wants the event it returns FALSE, so the event does what it did before. After a close, log-off or shutdown event it waits (`SleepEx`) instead of returning, since Windows ends the process as soon as the handler returns, and kills it at its own deadline anyway. | |
| one loop with signals | the owner is a compare-and-swap on unix, under an SRW lock on Windows | a second loop would split the signals between them |
| a deleted watch's event already in hand | watches deleted while callbacks run are marked and freed at the end of the round; the rest of the round skips them | any callback can delete any watch |
| callbacks that run too long | in Debug, each callback is timed; over 100 ms is reported on standard error | |
| sockets in event-loop code | the sockets block asks `cframeworkInsideEventLoop()` (a thread-local set while a loop runs) before it would wait | one socket type for threads and loops |

### WorkerPool

| What | Underneath | Why |
|---|---|---|
| the queue | a list under the pool's mutex, read from a head index; when the front half has been taken, the rest moves up | a pool that is never idle does not grow for ever; only `RunOn` adds, on the owner's thread |
| a job's return | the pool thread sends the context on `finished` with the size `RunOn` recorded; that size is checked against the channel when the job is queued | a mistake panics on the caller's thread, not later on a pool thread |
| `Threads = 0` | `threads.ProcessorCount()`: on Linux `sched_getaffinity`, so `taskset` and container CPU sets count; elsewhere `sysconf(_SC_NPROCESSORS_ONLN)`; at least 2 | as many as may really run at once |
| thread names | `<Name>-<n>`, the name cut to 20 bytes so the number fits Linux's 15 | |
| from an arena | the pool's own cleanup is registered after its threads', so it runs first and tells them to stop; their cleanups then wait for them | deleting the arena cannot wait for threads that were never told to end |

### Task

| What | Underneath | Why |
|---|---|---|
| switching between tasks | `switch.c`: a routine per CPU in file-level `__asm__` (x86, x86-64, 32- and 64-bit ARM, o32 and n64 MIPS, 32-bit PowerPC, ELFv2 PowerPC64, RISC-V 64, s390x, LoongArch 64): push what the calling convention says a callee keeps, store the stack pointer, load the other, pop, return into it. Floating-point registers where the target has an FPU, read from the compiler's own macros (`__SOFTFP__`, `__mips_hard_float`, `_SOFT_FLOAT`, `__riscv_flen`); PowerPC64 also keeps v20-v31. ARM runs it in ARM mode, which every ARM since ARMv4T has; Thumb callers reach it through the linker. Hidden symbols, so no PLT. Tested by switching 100,000 times with integer and floating-point values alive on both sides, at -O0, -O2 and -Os, on every CPU under qemu | not `ucontext`: removed from POSIX, missing from musl, a system call per switch in glibc. Not `setjmp`: glibc's fortified `longjmp` refuses to cross stacks |
| a new task's first switch | its stack is laid out as if it had switched away at the start of `cframeworkTaskBoot`, with the entry and its argument in two of the kept registers; the boot moves them into the first argument register and calls. MIPS and PowerPC64 also get the current `gp` or TOC, and a 16-byte or 32-byte frame for the callee | the switch has one code path for every context, new or not |
| Windows | fibers: `CreateFiberEx` with `FIBER_FLAG_FLOAT_SWITCH`, the loop's thread made a fiber the first time it runs tasks | Windows keeps per-thread records (the exception chain, the stack limits) that a hand-written switch would not know about |
| task stacks | `mmap`ed, with `mprotect` making the lowest page untouchable; Windows' fibers have their own guard pages. In Debug the stack is filled with `0xA5` first, and what is left unchanged tells how much was used | an overflow stops at once instead of overwriting whatever lies below |
| devices without memory protection (uClinux) | no guard page; the stack size is the only protection | |
| sanitizers | AddressSanitizer: `__sanitizer_start_switch_fiber` and `__sanitizer_finish_switch_fiber` around every switch, the loop thread's own stack learned at a task's first finish. ThreadSanitizer: a fiber per task, `__tsan_switch_to_fiber` before each switch | they would otherwise report false errors or miss real ones |
| knowing whether a call runs inside a task | the current task in thread-local storage, read through a small table of hooks (`cframeworkTaskHooks`) the task block installs in the memory block at its first task: `current`, `park`, `wake`, `parkThrough`, `waitReady`, `loop`, `leaving` | sockets, time, channels and DNS reach tasks without linking the task block: a program without tasks carries none of it |
| the scheduler | per loop a queue of tasks that can run and a list of tasks woken from other threads (under a mutex from the system allocator), each with its own link in the task, since a task can be on both at once (found by ThreadSanitizer); each round of `eventloop.Run` moves the woken ones over, then runs what was in the queue when the round began, each until it waits or ends. The loop does not wait while the queue or the list has something, and does not end while a task has not | a task that yields again and again cannot keep the loop from its sockets and timers |
| waiting (`park`) | the task records that it waits and switches to the loop; a wake sets a per-task flag and puts it on the woken list once. A wake that comes before the park makes the park return at once. A timeout is a one-shot timer on the loop, deleted after the wait; a cancellation wakes it | one mechanism for every block, and wakes from any thread |
| sockets in a task | `waitFor` asks the hooks to wait for readiness: a ready watch on the loop for the socket's handle, the task parked until it fires, the socket's timeout as the park's | the same socket code waits on a thread, returns `net.ErrWouldBlock` in a callback, and suspends in a task |
| channels in a task | the waiting task goes on the channel's own list for what it waits for (a message, or room), on its stack; the channel is unlocked and the task parked. Whatever signals the threads' condition wakes the tasks on its list too. A cancelled hand-over send takes its message back | threads and tasks wait on the same channel at once |
| `workers.RunAndWait` | the pool thread tells the waiter itself instead of sending on a channel: under a lock that the waiter reads `done` under too, so the waiter (and its memory) cannot go while being told. A task waits with `parkThrough`, which only a wake ends | the work holds the task's memory, so a cancellation cannot end the wait |
| `dns.Lookup` in a task | a `dns.StartLookup` on the task's loop whose answer wakes the task; the addresses are copied into a list from the caller's allocator before the lookup goes | |
| an arena closing the loop | the tasks are freed without running again; one parked on a channel is taken off its list (`leaving`), one in `workers.RunAndWait` is waited for first | what they hold from the arena was closed before the loop (cleanups run newest first): unwinding them would close it twice |

## 6. Command line

| You write | Underneath |
|---|---|
| `NewStringOption('f', "config", &configFile, "…")` and the other `New…Option` / `NewCommand` | brace initializers, so the tables can be static or local; the literals become `string`s at compile time |
| the target's type | checked with `__builtin_types_compatible_p` and `__builtin_choose_expr`: the wrong type leaves a `void` where a pointer belongs, which does not compile |
| `NewCommand(…, options, …)` | counts the options with `sizeof`; `NoOptions` is a table of one entry that the parser skips (`nil` cannot be counted that way: both compilers refuse the `sizeof` of a pointer used as an array) |
| `commandline.Run(NewArrayOf(Command, commands), …)` | a macro that turns the C array into a read-only array for the function underneath |
| help and messages | composed in a `StringBuilder` from the allocator `commandline.Run` was given, written with one `fwrite`: help to stdout, what was wrong to stderr |
| a wrong command line | the message and a "run … --help" hint, then `errors.Usage`; the runtime exits with 2 without printing more |
| option values | views of the command line's bytes; nothing is copied |
| `--help` | generated from the tables: a value's form (`<value>`, `<choice>`, `<duration>`, `<number>` or `<min-max>`), the choices, and the variable's current value as the default |
| operands | a view of the remaining arguments; nothing is copied |
| `NewSettingsFileOption('f', "config", "/etc/gatewayd.conf", "…")` | a designated initializer, with the default path and `cframeworkReadSettings`, a function in the block's own `settings.c` that calls `os.ReadFile` | only a program with a settings file reaches the filesystem's code: with the linker's garbage collection, the readme's example program stays at 41 KB instead of 67 |
| reading it | before the options: a first look at the command line finds `--config` (or `-f`) and `--help`; with help asked for, the file is not read, so a broken file does not hide the help. Then each line: `TrimSpace` (which takes a Windows line end too), `#` and empty lines skipped, the key up to the first space or tab, the value trimmed; the option's own `lineSet` checks it, with "<path>:<line>: <key>" where the command line says "--<key>" | one checker for both sources, so a value is refused for the same reasons with the same words |
| set twice, unknown keys | a byte per option marks what the file has set | |
| a file's strings | views of the file's bytes, read with `Main`'s allocator and given back when the command returns | nothing is copied, and nothing is left for the memory check to report |

## 7. Compiler capabilities and their fallbacks

| Feature | Used when the compiler has it | Fallback |
|---|---|---|
| atomics | `__atomic` builtins (GCC 4.7+, clang) | a lock table (older GCC) |
| the memory check's spinlock | `__atomic` exchange (GCC 4.7+, clang) | `__sync_lock_test_and_set` (GCC 4.1+) |
| thread-local storage | `__thread` | *planned*: `pthread_getspecific`, for C libraries without thread-local storage (old LinuxThreads-era uClibc) |
| compile-time checks | `_Static_assert` (GCC 4.6+, clang; any language mode) | an array whose size becomes -1 when the condition is false |
| "never returns" | `__attribute__((noreturn))` in every mode; C11's `_Noreturn` is not used, because C23 deprecates it | none needed |
| type of an expression | `__typeof__`, in every GCC and clang | none needed |
| evaluating each macro argument once | statement expressions `({ … })`, in every GCC and clang | none needed |
| choosing by type at compile time | `__builtin_types_compatible_p`, `__builtin_choose_expr` (GCC 3.1+, clang) | none needed |
| scoped cleanup | `__attribute__((cleanup))`, in GCC 3.3+ and every clang | none needed |

All fallbacks are forced by `cframework_test_fallbacks`.

## 8. Platform facts behind these choices

| Fact | Consequence |
|---|---|
| `uint_fast32_t` is 8 bytes with glibc but 4 with musl and mingw, on the same x86_64 and arm64 CPUs (checked against the real headers) | there is no platform-chosen `uint`; `usize` and exact types instead |
| `char` is signed on x86 and unsigned on ARM and PowerPC | `byte` for bytes, `string` for text |
| `long` is 32-bit on Windows and 64-bit on Linux | exact integer types only |
| GCC 15 and later default to C23, where `bool` is a keyword | `bool` comes from `<stdbool.h>`, never a `typedef` |
| GCC 3.4 has no `_Static_assert`, no atomic builtins, and rejects a repeated `typedef` | the fallbacks in section 7 |
| macOS has no unnamed POSIX semaphores, and its `pthread_once_t` does not start at zero | Semaphore dropped; `Once` built on atomics |
| `WSAPoll` mishandles failed connections on Windows 10 LTSC 2019 | the Windows event loop does not use it |
| `SetThreadDescription` exists only from Windows 10 version 1607 | looked up at run time |
| ARMv5 has no LDREX/STREX, so the compiler turns every atomic operation into a call to a `__sync_*` helper; GCC's libgcc has them (on the kernel's helper page), zig's runtime does not (found 2026-10-23, zig 0.17) | cframework supplies them for ARMv5 Linux (`sync_helpers_arm.c` in the memory block, which every program has): one lock held with `SWP`, ARMv5's one atomic instruction, which works on every kernel; a busy lock yields the processor. The compiler reserves the `__sync` names, so the functions get them only as symbols (`__asm__` labels). The whole suite passes on ARMv5 since 2026-10-24. |
| glibc takes static thread-local storage and the guard page out of a thread's requested stack; musl adds them on top. zig's Debug runtime has 256 KB of thread-local storage. | `threads.New` adds them on glibc, so `StackSize` is usable stack everywhere |
| ThreadSanitizer cannot follow `setjmp`/`longjmp` on GCC 16 and clang 23 with glibc 2.44 (found 2026-10-24) | the ThreadSanitizer run of the unit tests leaves out the tests' expected panics |
| unlinking a folder fails with `EISDIR` on Linux and `EPERM` on macOS and the BSDs; a few old systems say `EEXIST` for a folder that is not empty | both are recognised (section 9) |

## 9. Filesystem

| You write | Underneath | Why |
|---|---|---|
| any path | copied into a 4 KB buffer on the stack with a terminating zero for the OS call; longer gives `os.ErrNameTooLong`, an empty path or one holding a zero byte gives `errors.NotFound` | no allocation for a path; Linux refuses longer paths anyway, and a zero byte would cut the name short where the OS reads it (`"report.txt\0.exe"`) |
| every descriptor | opened with `O_CLOEXEC` | programs started by this one (compilers run by the build system) never inherit its files |
| every read, write and open | repeated when a signal interrupts it; writes loop until everything is written; at most 1 GB per call | short writes and `EINTR` never reach the caller |
| `close` | not repeated when interrupted | Linux has closed the descriptor by then; repeating could close another thread's new file |
| 32-bit unix | `_FILE_OFFSET_BITS=64` | sizes and offsets beyond 2 GB |
| `os.ReadFile` | reads into exactly the size the OS reports, then one more read of up to 4 KB checks the end is really there; only a file that grew, or one whose size the OS does not know (`/proc` reports 0), continues through a growing list, copied into an exact array at the end | one allocation and no copy for an ordinary file, and the array's length is its allocation's, as `DeleteArray` needs |
| `os.WriteFile` | opens `<path>.<process id>-<counter>.tmp` with `O_EXCL`, writes, closes (a network file system may report a failed write only there), then `rename` over the target; on any failure the new file is removed | `rename` within one folder is atomic on every unix file system; the name is unique across threads and processes. The target ends up with the new file's permissions. |
| `os.Open(…, os.ForReading, …)` on a folder | `fstat` after opening, `os.ErrIsADir` | unix opens a folder for reading, and only the first read would fail |
| `os.Sync` | `fsync`; on macOS `fcntl(F_FULLFSYNC)` first | macOS's `fsync` leaves the data in the drive's own cache |
| `os.Stdout()` and the other two | three `File` records made at compile time for descriptors 0, 1 and 2; `os.Close` on one of them panics | they belong to the process; writes go straight to the descriptor, so output never sits in a buffer when a program ends or crashes |
| `FileInfo.Modified` | `st_mtim` (`st_mtimespec` on macOS), in nanoseconds | the build cache compares it exactly |
| `FileInfo.Identity` | `st_dev` and `st_ino` | with size and time, tells an unchanged file without reading it |
| `os.ReadDir` | `open` with `O_DIRECTORY`, then `fdopendir`; names back to back in one list, entries in another, pointed at the names once both are complete (the names' list moves while it grows); `qsort` by bytes. The kind comes from `d_type`; when a file system leaves it unknown, or the system has no such field, from `fstatat` without following links | two growing allocations for any number of entries; no `stat` per entry where the file system says the kind |
| `os.MkdirAll` | `mkdir`; on `ENOENT`, each missing folder from the top down, accepting ones that exist already or that another program makes meanwhile; a file in the way gives `os.ErrNotADir` | as `mkdir -p` |
| `os.RemoveAll` | `unlinkat` and `openat(O_NOFOLLOW)` relative to each folder's descriptor, depth first; a folder is read again until a pass finds nothing left, since removing entries while reading can make the reading skip some | a link is removed, never followed, so a link to `/` inside a build folder cannot empty `/`; a deep tree is no limit on the path length |
| `os.Remove` on a folder | `os.ErrIsADir` whether the OS says `EISDIR` (Linux) or `EPERM` (macOS, BSDs) | the same error everywhere |
| Windows | UTF-8 paths become UTF-16 with `\` in a stack buffer; an absolute path beyond `MAX_PATH` gets the `\\?\` prefix, but only when it has no `.` or `..` parts, which the prefix would pass to the file system as they are. Files open with every `FILE_SHARE_` flag, so renaming and removing an open file behave as on unix. `MoveFileExW(MOVEFILE_REPLACE_EXISTING)` for `os.Rename` and `os.WriteFile`; `FindFirstFileExW` for `os.ReadDir`, a symbolic link being a reparse point tagged `IO_REPARSE_TAG_SYMLINK`; `GetFileInformationByHandle` for `FileInfo` (the volume serial number and file index are the identity); `GetStdHandle` for the standard files. Permissions are ignored. A folder that `CreateFileW` refuses with "access denied" is reported as `os.ErrIsADir`. | Windows' own conventions, behind cframework's |

## 10. Process

| You write | Underneath | Why |
|---|---|---|
| `exec.New` | `posix_spawn`, with the folder set by `posix_spawn_file_actions_addchdir_np` (glibc 2.29, musl 1.1.24, macOS 10.15, FreeBSD 13.1). Older C libraries, when a folder is asked for, and `cframework_test_fallbacks` use `fork` and `execve` instead, with a close-on-exec pipe that carries `execve`'s error back: it closes empty when the program has started. | `posix_spawn` does not copy this process's memory, as `fork` does; the build system is large and starts many compilers |
| a program name without `/` | each PATH folder in turn, an empty entry meaning the current folder; a regular file that `access(X_OK)` accepts; without PATH, `/usr/bin:/bin` | the shell's rules, with a clear error: not there, or there but not allowed |
| the child's signals | every handler back to the default, and nothing blocked (`POSIX_SPAWN_SETSIGDEF`, `POSIX_SPAWN_SETSIGMASK`; by hand after `fork`, where signals are also held across the `fork`) | cframework ignores `SIGPIPE`; a compiler must not inherit that |
| the child's files | standard input from `/dev/null`; output inherited, to `/dev/null`, or both standard output and error to one pipe. Every other descriptor is close-on-exec already (pipes with `pipe2(O_CLOEXEC)`). macOS has no `pipe2`, so its spawns use `POSIX_SPAWN_CLOEXEC_DEFAULT`, which passes on only what is named. | a pipe end leaked into another child keeps that pipe open, and a wait for its end would hang |
| `Environment` | the inherited `environ`, less the names the options replace, then the options' entries; built with the arguments in one allocation, freed once the program has started | |
| captured output | read while the program runs, 4 KB at a time, kept up to the limit | a pipe holds only 64 KB: a program writing more would block forever if nobody read |
| captured apart | a second pipe for standard error; both are read as `poll` says they are ready, each kept up to the limit | a program blocked writing to one while the other is read would never finish |
| a program that leaves another holding the pipe (`sleep 3 &`) | a quiet pipe checks every 100 ms whether the process has ended; if so, what is there is read and the rest is not waited for | the wait ends when the process does, not when its children do |
| waiting for the end | `waitid(WNOWAIT)` sees the end without collecting it; the end is then collected under the process's lock. A timed wait checks with `WNOHANG`, pausing 1 ms, doubling up to 20 ms. | once an end is collected the OS may give the id to another program; `exec.Stop` holds the same lock, so it can never kill a stranger |
| `ExitCode` after a signal | 128 + the signal number | as shells report it; `ExitCode != 0` stays the test for failure |
| Windows | `CreateProcessW` with one command line, each argument quoted by the C runtime's rules (backslashes doubled before a quote, quotes escaped); `.bat` and `.cmd` programs are refused with `errors.NotSupported`, since cmd.exe's own quoting has let crafted arguments run commands ("BatBadBut"). Only the child's three handles are inherited, named in a `PROC_THREAD_ATTRIBUTE_HANDLE_LIST`. The environment block is UTF-16, with names compared without regard to case. Pipes cannot be polled, so waiting checks them for bytes (`PeekNamedPipe`) between pauses of 1 ms doubling up to 10 ms. `exec.Stop` is `TerminateProcess(…, 1)`; `ExitCode` is the whole 32-bit code (a crash is a negative NTSTATUS), `Signal` is 0. `PATHEXT` lists the extensions a name without one is tried with. `os.LookupEnv` reads a UTF-8 copy of the environment made once, so values can be views. | |

## 11. Hash

| What | Underneath | Why |
|---|---|---|
| words | read and written little-endian a byte at a time | the same hash on every CPU; compilers turn the four loads into one where that is right |
| the rounds | all seven written out, each with its row of the message schedule (the specification's permutation applied once more per round), the mixing always inlined | every index becomes a constant and the state stays in registers: a loop over the rounds runs at half the speed with `-O2` |
| whole blocks | compressed straight from the input when more input follows them; only the last block of a chunk is kept back | the last block of a chunk carries the end flag, and the very last the root flag, so it must wait for more input or the finish |
| the tree | finished chunks' chaining values on a stack of 54, merged as the count of chunks gains trailing zero bits | 54 levels cover 2^64 bytes; no allocation for any input |
| `blake3.Finish` | works on a copy of the right edge of the tree | more can be added afterwards |
| `FormatHash(hash)` | the hash is copied into a one-element array literal that lives until the end of the formatting call | `FormatHash(blake3.OfString(text))` works without a variable |

## 12. brick

| What | Underneath | Why |
|---|---|---|
| which blocks | every line of the program's `.c` and `.h` files, and then of each block's headers and implementation files, that starts with `#include <cframework-`: the folder name is the block | no preprocessor run; a block that uses another brings it in |
| which files | the matching platform suffix rule of cframework's own blocks: a last `_word` that names no platform (`_test` aside) does not count | `net_windows.c` sits next to `net_unix.c` |
| the compile | the toolchain's command, then `-std=c23`, warnings as errors, `-ffunction-sections -fdata-sections` (and `--gc-sections`, or `-dead_strip` on macOS, at the link: only what the program reaches is kept), the mode's optimisation (with GCC in Debug, `-O0 -ftoplevel-reorder`: at `-O0` GCC otherwise keeps every unused `static` variable, so each package table and the inline functions it names would be compiled into every object), the platform defines, `-Dcframework_root="…"`, `-I` cframework and the project, then `-MD -MF <dependency file> -c <source> -o <object>`; run in the project's folder with output captured | the dependency file lists every header the compiler read |
| the cache key | BLAKE3 over a version tag, the toolchain's identity, the target, the mode, every flag, the source's path and its contents, with a zero byte between parts | the path is in the object (assertions, debug information), so it belongs in the key |
| a manifest | text: `brick 1`, then the newest version first, up to 8: `object <hash>` and one `header <hash> <size> <modified> <volume> <number> <path>` per header | going back to an earlier header (switching branches and back) finds the object made then |
| checking a header | unchanged when size, time and identity are as recorded; otherwise hashed again | headers that did not change are not read |
| a header changed in the last 2 seconds before it was recorded | recorded without size and time, so it is always hashed | a change within the same clock tick would not show in its time, as with git's "racily clean" files |
| objects | `objects/<2>/<hash>.o`, named by their contents; compiled into `temporary/<key>-<time>-<number>.o` first, then renamed in | identical objects are kept once; brick processes running at once never see half an object |
| the link | only when its stamp (`.<program>.link` next to the program: a hash of the toolchain, the objects' names and the libraries) differs; into `.<program>.new`, then renamed over the program | a change that compiles to the same objects (a comment) relinks nothing; a failed link leaves the last program |
| a toolchain's identity | the hash of its command, its `--version` text and its file's size, time and identity | a compiler upgraded in place gets a new identity, so nothing stale is reused |
| `cframework_root` | defined for every compile as cframework's folder | brick finds the cframework it was built from; other programs may ignore it |
| parallel compiles | a WorkerPool of `threads.ProcessorCount()` threads; the jobs come back on a channel with room for all of them | pool threads never wait; output shown whole per file |
| standard output | `fwrite` for now | cframework has no standard output of its own yet |
| zig | `zig cc -target <triple>` plus the target's flags; zig keeps its own C library builds in its cache (`$XDG_CACHE_HOME/zig`) | the first build for a target is slow while zig builds that C library |
| `brick test`: unit tests | the program's files and every `*_test.c` with the blocks they use; the testing block's `brick.block` says `replaces cframework/runtime`, so the runtime's implementation files are left out | the testing block has the test program's `main`, panic functions (which a test can catch) and the common errors |
| program tests | built one by one into `output/<variant>/program-tests/<name>`, so a program's name is its own (`argv[0]`, for its help); run in the output folder with standard output and error captured apart; one minute each | a program's messages must go to the stream it says |
| must-not-compile tests | compiled in parallel, uncached, into the cache's temporary folder and removed | a refusal is the result; there is nothing to keep |
| Windows targets | brick's Windows VM (vm.c, brick/windows-vm/): every run of a test batch in one boot. A FAT exchange disk (mkfs.fat, mtools) holds the programs and one job line per run, attached as a USB stick: Windows mounts a FAT disk without a partition table only when it is removable; qemu boots the installed Windows with its system disk in snapshot mode; Windows signs in by itself, the agent runs the jobs (standard input from `NUL`, standard output and error to files, a time limit each), writes the results to the exchange disk and turns the VM off; brick copies the results back. windows-386 runs in the same 64-bit VM. Without the VM the tests are linked only. | real Windows, not an imitation of it; one boot (about a minute) per batch, not per program |
| the VM's install | `brick/windows-vm/autounattend.xml` installs Windows 11 Pro from the user's ISO without questions: legacy BIOS and MBR (Setup's TPM, Secure Boot, memory and CPU checks switched off through `LabConfig`), Microsoft's generic installation key (it installs, it does not activate), a local administrator `brick` signed in automatically, no network. `brick-setup.cmd` installs the agent to start at every sign-in, turns off sleep and updates, and excludes the test folders from virus scanning | an image made once, then only ever booted in snapshot mode |
| program names on Windows | `brick` names them `<name>.exe`; cframework's command line shows a program's name without its folder and without `.exe` | help reads `usage: gatewayd`, as on unix |
| a panic's exit status | 134 on unix (`SIGABRT`), 3 on Windows (`abort`, with the error-report dialog switched off by the runtime); program tests say both, with `(unix)` and `(windows)` | each OS's own way of ending at once |
| the sanitizers | `-O1 -g` and `-fsanitize=address,undefined -fno-sanitize-recover=all`, or `-fsanitize=thread`, at compile and link; leak detection off, and ThreadSanitizer builds without the tests' caught panics (`cframework_test_without_panics`) | some tests panic halfway through on purpose, and what they held is never freed; ThreadSanitizer cannot follow the `longjmp` that catches a panic |
| a variant's output | `output/<target>-<mode>[-<compiler>][-<standard>][-fallbacks][-asan\|-tsan]` | variants never overwrite each other's programs |
| the bootstrap and the testing block | `bootstrap.h` defines `cframework_bootstrap`, and the testing block's file compiles to nothing with it | the bootstrap compiles every implementation file, and would otherwise have two `main`s |

## 13. Windows

| What | Underneath | Why |
|---|---|---|
| `main` | reads the command line again with `GetCommandLineW` and `CommandLineToArgvW`, and turns it into UTF-8 in one allocation; sets the console to UTF-8 output | main's own arguments are in the system's "ANSI" code page, which cannot hold every name |
| `windows.h` | every Windows file defines `WIN32_LEAN_AND_MEAN`, which also keeps out the `byte` type of `rpcndr.h` | cframework's names no longer meet Windows': its `Sleep` and `DeleteFile` are `chrono.Sleep` and `os.Close`, and a package's fields are short names (`Delete`, `Open`) that no Windows macro takes. A program may include `windows.h` freely. |
| `threads.ProcessorCount()` | `GetActiveProcessorCount(ALL_PROCESSOR_GROUPS)` | machines with more than 64 processors have several groups |
| thread names | `SetThreadDescription`, looked up at run time, from inside the new thread | Windows 10 before 1607 has none |
| the atomics' lock table | 64 SRW locks, which start as zero | as on unix |
| a timed condition wait | measured with the performance counter, and waited again for what is left until the whole time has passed | Windows' timeouts follow the system's clock tick and can end a wait a little early; `errors.Timeout` must mean the time has passed |
| "path not found" | the path's parents are looked at, from the nearest, until one exists: a file there gives `os.ErrNotADir`, as on unix; a folder opened as a file gives `os.ErrIsADir`, however Windows words it (with a trailing slash it says "path not found") | the same errors on every OS |


## 14. Sockets

| What | Underneath | Why |
|---|---|---|
| a new socket | `SOCK_NONBLOCK \| SOCK_CLOEXEC` in the `socket` call (Linux, FreeBSD); `fcntl` just after on macOS, safe there because the exec block spawns with `POSIX_SPAWN_CLOEXEC_DEFAULT`. Windows: `WSASocketW` with `WSA_FLAG_NO_HANDLE_INHERIT` and `WSA_FLAG_OVERLAPPED`, then `FIONBIO`; accepted sockets lose their inherit flag with `SetHandleInformation`. Winsock is started by the first socket and never stopped. | no program started later holds a socket open; overlapped sockets are what the event loop's readiness interface takes |
| a call that would block | `poll` on that one socket (unix) or `select` with one socket (Windows), for the socket's timeout, then the call again | Windows' `WSAPoll` does not report a failed connection on Windows 10 LTSC 2019; one socket in an `fd_set` meets no limit |
| `net.Send` | repeated until all is sent; `MSG_NOSIGNAL` on Linux and FreeBSD, `SO_NOSIGPIPE` on macOS's TCP sockets | a closed connection is an error, never a signal that ends the process |
| a datagram longer than the buffer | `recvmsg`, whose `MSG_TRUNC` flag says so, on every unix; Windows fails the call with `WSAEMSGSIZE` | `recvfrom` cuts the datagram silently |
| dual-stack | `IPV6_V6ONLY` off for every IPv6 socket, ignored where the OS refuses (OpenBSD). IPv4 addresses go to the OS as `::ffff:a.b.c.d`, and come back from it as IPv4. | one socket for both; the same `Address` whichever way a peer arrived |
| reusing a port | `SO_REUSEADDR` on every TCP socket on unix, before it binds; never on Windows, which gets `SO_EXCLUSIVEADDRUSE` on every socket | unix's lets a listener restart while old connections are in TIME_WAIT; Windows' would let another program take the port |
| ICMP "port unreachable" on Windows | `SIO_UDP_CONNRESET` off for every UDP socket, on again when one is connected | Windows otherwise fails the next receive of any UDP socket, which would break a server whenever one peer went away |
| keepalive | `TCP_KEEPIDLE` (macOS: `TCP_KEEPALIVE`), `TCP_KEEPINTVL`, `TCP_KEEPCNT`, in whole seconds rounded up; on Windows the same names (Windows 10 1709 and later) | |
| hop limit, do-not-fragment | `IP_TTL` / `IPV6_UNICAST_HOPS`; `IP_MTU_DISCOVER` and `IPV6_MTU_DISCOVER` on Linux, `IP_DONTFRAG` and `IPV6_DONTFRAG` elsewhere, `IP_DONTFRAGMENT` on Windows. An IPv6 socket sets the IPv4 option too, for its IPv4 peers. | |
| multicast | RFC 3678's `MCAST_JOIN_GROUP` and `MCAST_LEAVE_GROUP`, which take an interface index on IPv4 and IPv6. Sending through an IPv4 interface: unix takes one of its addresses (looked up with `getifaddrs`), Windows the index written as `0.x.x.x`; the BSDs take IPv4's multicast TTL and loop as one byte. | |
| `net.ReadInterfaces` | unix: `getifaddrs`, whose entries are grouped by name (an interface's addresses come as separate entries, in any order), the MTU from `SIOCGIFMTU`, the MAC from the `AF_PACKET` (Linux) or `AF_LINK` entry. A link-local IPv6 address from the BSDs and macOS carries its scope in its third and fourth bytes (KAME's way), which are cleared and the scope set. Windows: `GetAdaptersAddresses`, the name being the alias the user sees ("Ethernet"). Counted first, then filled, so the lists never move under the views into them. | |
| Windows' adapter records | read through aligned copies | 32-bit Windows places them 4 bytes apart where their types (which hold a 64-bit field) ask for 8; reading one in place is undefined, and a Debug build's sanitizer stops there |
| qemu | a test under qemu's user mode sees `BRICK_EMULATOR=qemu`; the socket tests then take `errors.System` from `IPV6_MULTICAST_IF`, which qemu 11.1 does not pass on (it answers ENOPROTOOPT), and nothing else | an emulator's gap must not hide a fault on a real kernel, nor fail a matrix that real kernels pass |
| an IPv6 scope's name | `if_nametoindex` and `if_indextoname` on unix; Windows' aliases through `ConvertInterfaceAliasToLuid` and `ConvertInterfaceLuidToAlias` | `fe80::1%Ethernet` reads as the listing names it |


### DNS

| What | Underneath | Why |
|---|---|---|
| `dns.Lookup` | `getaddrinfo` on unix, `GetAddrInfoW` on Windows (the name converted from UTF-8 first; Winsock started once), with family unspecified and socket type `SOCK_STREAM`; the addresses are counted, the list made in one allocation, and repeated addresses dropped | one entry per address: without a socket type the C library repeats each per type; one allocation, so running out of memory is reported, never half an answer |
| no `AI_ADDRCONFIG` | the C library's RFC 6724 sort already puts IPv6 last when this machine cannot reach it | with `AI_ADDRCONFIG`, a machine with only loopback (a test VM) cannot look up `localhost` on some systems |
| `dns.StartLookup` | the lookup, from the system allocator, waits in a queue (a mutex and a condition) for one of two threads, started at the first lookup with `locks.RunOnce` and never stopped; the thread sends it back on the lookup's own channel of capacity 1, which the loop watches. The watch goes as the answer is handed over, so a loop with nothing else to do ends | the thread never waits to send; the C library's call cannot be interrupted, so a lookup cannot be stopped midway, only dropped |
| dropping a lookup | one atomic state, *running*, *answered*, *abandoned*. Still in the queue: taken out and freed. Being looked up: *abandoned*, and the thread frees it when the C library returns. *Answered*: the message is in the channel or about to be; deleting takes it, then frees | the thread and the loop never both free it, and no channel is deleted with a message in it |
| an arena's loop | the lookup registers a cleanup with the loop's allocator (`cframeworkEventLoopAllocator`), newer than the loop's own, so the arena deletes the lookup before the loop | |
| a channel watch deleted inside a callback | the loop skips it for the rest of the round without reading its channel, which its owner may have deleted already | found with the DNS block: a dropped lookup's channel is freed by another thread while the round goes on |
## 15. Packages

| What | Underneath | Why |
|---|---|---|
| `strings.NewBuilder(...)` | `strings` is a `static const` table in the block's header, one field per `cframework_strings_<Name>`, typed with `__typeof__` of the function, so no signature is written twice | constant and visible, the compiler turns every call into a direct one (checked in the machine code of a release build); a table a file does not use costs nothing |
| ignored errors through a table | the field carries `warn_unused_result` (GCC honours it on function-pointer fields); clang ignores that there, so the `error` type itself carries the mark for clang | an ignored error stays a compile error whichever way a function is called |
| leaks from a package's function | the site is the function's name and its caller's return address, which the report gives as an offset into the program (`__ehdr_start`, `__ImageBase`, `_mh_execute_header` mark where it starts): `allocated by strings.NewBuilder, called from the program at 0x26bb`; `addr2line -e program 0x26bb` gives the file and line | a table call cannot carry `__FILE__` and `__LINE__` as a macro did |
| `Deferred(net, DeleteSocket)` | pastes the package and name into `cframework_net_DeleteSocket`: a cleanup must name a real function | |
| `Formatted("{} took {}", ...)` | counts the values, takes the format as a literal, and records the file and line, in one value that `strings.AppendFormat`, `strings.Format` and `logs.Write` take | the three checks the formatting macro made, kept through a table call |
| `strings.Format("…", …)`, `strings.AppendFormat(&b, "…", …)` | macros named `Format` and `AppendFormat`: `strings.Format(…)` becomes `strings.Format(NewArrayOf(byte, (byte[1024]){}), Formatted(…))`, since a macro's name is not expanded again inside it, so the call still goes through the table's field. The room is a compound literal, which lives until the caller's block ends | Go's form, without `Formatted` at the call; the cost is the two names, claimed as the built-ins claim theirs, and 1 KB of stack, zeroed, for each call written in a block |
| `os.WriteStdout(text)`, `os.WriteStderr(text)` | `os.WriteString` to the standard file, returned as `cframeworkErrorToIgnore`: the same pointer as `error`, under a type without clang's must-use mark, and the functions without GCC's | the one error a program may drop, as Go's `fmt.Println`'s; kept, it converts to `error` as it is |

| package constants (`os.KindDir`, `net.Udp`) | each enum's constants are `cframework_<package>_<Name>`, and the table holds them as fields; GCC and clang fold a constant table's fields where C asks for a constant in a file-level initializer, so `static Duration pause = 20 * chrono.Millisecond;` compiles | a `case` label needs a true constant: GCC refuses a field there, so cframework's own `switch`es use the `cframework_` names; programs compare with `==` |
| functions per type (`SessionArrayNew`, `JobChannelSend`, `atomic.LoadBool`) | `static inline` functions written by `DefineArray` and `DefineChannel` next to the type, or once per type in the header (the built-in types' arrays, the atomics); the atomics sit in their package's table, the others are called by name, since a table cannot have a field per user type | the type is checked like any C function's arguments, where a macro for any type would accept anything with the right fields; the four built-ins are macros for any type, and keep the type they are given, so a mix still fails where the result is used |
| package errors (`net.ErrAddressInUse`) | the error's record is `cframework_net_ErrAddressInUse`, with a fixed address, and the table holds that address; `==` compares addresses, as before. The errors several packages share are the package `errors`, in the vocabulary; a program's own errors keep `DeclareError` and `DefineError` | a table can hold an address, never the value of another file's variable |

## 16. C23

| What | Underneath | Why |
|---|---|---|
| `nil` | `nullptr` | a null of its own type: passing `nil` where a number is meant does not compile |
| enums | `enum : uint8` | one byte, and the same layout on every compiler; `Address` went from 28 to 24 bytes |
| `alignof` of a value in a macro | `alignof(typeof(value))` | C23's `alignof` takes only a type; GCC's `__alignof__` took values too |
| sizes for allocations | `ckd_add` and `ckd_mul` from `<stdckdint.h>` | one call computes and checks; no hand-written `usizeMax / size` left to get wrong |
| `Formatted("text")` without values | the values array always ends in one empty value, which the count leaves out | an empty initializer cannot size an array |
| the matrix | C23, and C2y (the next standard) on the wide run | new compilers move to the next standard by default |
| `auto name = NewStringOf("text")` | the compile-time checks inside the built-ins (a pointer passed where an array belongs, an element wider than a byte) are `sizeof(char[1 - 2 * !!(mistake)]) - 1`: 0, or an array of size -1 | C23 refuses a struct defined in an `auto` variable's initializer, which the older trick, a bit-field of size -1, was |

## 17. Random numbers

| What | Underneath | Why |
|---|---|---|
| Linux | `getrandom(…, 0)`, in a loop: it waits once, until the kernel's pool is seeded, and gives at most 32 MB a call. Before 3.17 (`ENOSYS`), and under `cframework_test_fallbacks`: `poll` on `/dev/random` until it is readable, which is how those kernels say the pool is seeded, then `/dev/urandom` | `/dev/urandom` alone gives bytes from an empty pool at boot on old kernels; the wait happens once per process |
| macOS, the BSDs | `arc4random_buf`, which cannot fail | |
| Windows | `BCryptGenRandom` with the system's preferred generator, at most 1 GB a call; linked with `bcrypt` | its length is a `ULONG` |
| no bytes from the OS | `Panic` | callers would need an error path no test could ever take |
| `entropy.Below(limit)` | a value drawn again while it is below 2^64 mod `limit`, computed as `(0 - limit) % limit`; then `% limit` | without the redraw the low results would be likelier |

## 18. Logging

| What | Underneath | Why |
|---|---|---|
| a line | built in a 2 KB array on the stack by a StringBuilder without an allocator; `strings.Format` writes the time (`FormatTime(chrono.WallNow())`), the level, the name and the text; when it is full, " [cut]" goes into 8 bytes kept back for it | logging must work when memory has run out, and a cut line says so |
| writing it | one `os.WriteString` for standard error and files, one `net.SendString` on a connected UDP socket for a server, `syslog(priority, "%.*s", …)` for syslog. A file log holds a mutex around its write, so `logs.Reopen` can swap the file under it | one write is never mixed with another's on a file opened for appending, or on a pipe |
| the journal | `JOURNAL_STREAM` names the journal's socket as `<device>:<inode>`; the log compares it with `fstat` of standard error, then starts each line with `<3>`, `<4>`, `<6>` or `<7>`, syslog's numbers, and leaves out the time and name | children inherit the variable while their standard error is something else |
| syslog | `openlog(name, LOG_PID \| LOG_NDELAY, LOG_DAEMON)`; the name is the log's own terminated copy, kept until `logs.Delete`. A second syslog log in a process panics | syslog has one name and one connection per process; Windows has none: `errors.NotSupported` |
| levels | `logs.Error` is 1, so the zero `LogOptions` level means `logs.Info`; a line below the log's level returns before anything is built | |

## 19. Pid files

| What | Underneath | Why |
|---|---|---|
| unix | `open` with `O_CREAT`, `O_CLOEXEC` and `O_NOFOLLOW`, then `flock(LOCK_EX \| LOCK_NB)`; only once held is the file emptied and the id written | an `flock` belongs to the open file, so even a second hold in the same process is refused, which `fcntl`'s locks would allow; the lock goes when the descriptor closes, however the process ends; a symbolic link planted in a shared folder is refused |
| Windows | `CreateFileW` for writing with `FILE_SHARE_READ` only and `OPEN_ALWAYS`, then `SetEndOfFile` and the id | a second copy cannot open it to write (a sharing violation, `errors.AlreadyExists`), anyone can read the id, and the hold goes with the handle |
| releasing | unix: the file is removed while still held, then closed, so no other copy's file is ever removed. Windows: closed, then removed; when another copy already holds it, the removal fails, as it should | |
| an arena | the hold registers a cleanup that closes it; the file stays, so the next run takes it over | |

