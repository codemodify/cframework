# cframework design

Status: the design cframework is built to, first agreed on 2026-10-23.
Sections 16 and 17 track what was filled in while writing and what is still open.

## 1. Goals

- **A readable subset of C.** A small vocabulary of common-sense names replaces the hard parts of C syntax:
  `const` placement, pointer declarators, function-pointer syntax, platform-sized integers.
- **C speed, Go syntax and style, Rust-like safety where C allows it, Zig ideas.** The vocabulary costs nothing at
  runtime. Code reads like Go: `package.Name` calls, Go's names and built-ins, errors as values, channels and tasks
  (section 7, "Reading like Go"). Safety comes from types that carry their length, explicit allocators, contract
  checks and build modes.
- **Compiled in, not linked.** A program includes the blocks it needs. Code and binary size stay under the developer's control.
- **From desktops and servers down to old routers and small IoT devices** (section 2).
- **Clean, robust, small, fast. No luggage.** Nothing is designed to fit one application, and nothing is kept
  for backward compatibility. Anything that carries history rather than value is put on the table to be rejected.

## 2. Platforms

| OS / C library | CPUs |
|---|---|
| Linux (glibc or musl) | 386, amd64, arm (ARMv5 and later), arm64, mips, mipsle, mips64, ppc, ppc64le, riscv64, s390x, loong64 |
| Windows | 386, amd64, arm64 |
| macOS | amd64, arm64 |
| FreeBSD | amd64 |

Section 18 says which of these run the tests, and which are only built and linked.

Devices with an old C library or an old vendor toolchain need neither: zig builds for their CPU, and a static musl
binary brings its own C library. What it still meets is the device's kernel: Linux 2.6 at least, with cframework's
own fallbacks below 2.6.27.

Consequences:

- Big-endian targets exist (MIPS, PowerPC, s390x), so wire formats are always encoded with explicit byte order.
- `long` is 32-bit on Windows and 64-bit on Linux, so only fixed-size integer types are used.
- Windows 10 is the oldest Windows version (`_WIN32_WINNT=0x0A00`), so every current Windows API can be used
  directly.

MSVC is not supported for now; it may be added later (section 17).

## 3. C standard

**C23** is what cframework and its users write, from 2026-10-24 (it was C99 until then): GCC 15 and clang 19 are the
oldest compilers, and zig's compiler (clang 22 in zig 0.17) builds every cross target.

Why C23 can be the minimum: the reason for C99 was device vendors' old compilers, and zig builds for those devices
without them (section 2). The language standard has no bearing on the hardware: a C23 program built for a 2005 MIPS
router runs there as the same program in C99 would.

What cframework takes from C23:

| C23 | Used for |
|---|---|
| `constexpr`, `typeof`, `alignof`, `static_assert`, `bool`, `nullptr` | `nil` is `nullptr`: a null no integer can be mistaken for; compile-time checks; the package tables' field types |
| `auto` | `auto line = strings.NewBuilder(allocator, options);`: a local whose type is that of its value, as Go's `:=`. A `var` alias was tried and dropped: Windows' COM headers (and Linux's `curses.h`) name parameters `var`, and a macro would rewrite them |
| `[[nodiscard]]`, `[[noreturn]]`, `[[maybe_unused]]` | must-use functions, panics, the package tables |
| enums with a fixed type, `enum : uint8` | every enum is one byte, the same on every compiler: `Address` is 24 bytes |
| `<stdckdint.h>`: `ckd_add`, `ckd_mul` | every size computed for an allocation: an overflow is caught, never wrapped |
| `{}` | the empty initializer, for zeroed values |
| `__VA_OPT__` | `Formatted("text")` without values |
| `#embed` | later: certificates and keys built into a program (TLS) |

Extensions of GCC and clang that cframework still uses, since C23 has nothing for them: `__attribute__((cleanup))`
(`Deferred`), statement expressions `({ … })` (each macro argument evaluated once), `__builtin_types_compatible_p`
and `__builtin_choose_expr` (compile-time type checks), `__attribute__((warn_unused_result))` on a package table's
fields (GCC takes `[[nodiscard]]` only on functions), and the folding of a constant table's fields in a file-level
initializer (`static Duration pause = 20 * chrono.Millisecond;`), which both compilers do. A `case` label still
needs a true constant, so package constants are not used there (GCC refuses; clang folds them).

- Every detail cframework hides is listed, with how and why, in [under-the-hood.md](under-the-hood.md). A new
  hidden detail is not finished until it is listed there.
- cframework's implementation files use what a compiler or CPU has and fall back where it does not (atomics a CPU
  cannot do lock-free, poll() where there is no epoll or kqueue). Defining `cframework_test_fallbacks` forces every
  fallback, so tests run both paths.
- Not used: variable-length arrays, `_Complex`, plain `inline` (only `static inline`).

## 4. Blocks

- A **spec** is one header in the `cframework/` folder, `os.h`, with a symlink beside it named without the
  `.h`. Programs include the link: `<cframework/os>`, `<cframework/concurrency/threads>`. An area with several
  specs is a folder of them (`concurrency/`, `network/`).
- An **implementation** is a folder of `.c` files at the same path under `impl/<family>/`:
  `impl/zebra/concurrency/threads/`. `zebra` is the first family; another goes beside it as `impl/<family>/`.
- The developer chooses which implementation backs each spec, with `implementation cframework/concurrency/threads
  <family>` in the project file; zebra is the default. Another family can replace zebra without changing
  application code.
- **Application code includes only cframework spec headers and ISO C headers.** It never includes
  `<unistd.h>`, `<windows.h>`, `<pthread.h>`, `<sys/socket.h>` and so on. Needing one means a spec is missing.

```c
#include <cframework/types>
#include <cframework/concurrency/threads>
#include <cframework/concurrency/channels>
```

- The headers stay `.h` files, so editors, GitHub and every other tool see C; the links give includes their short
  form, and compilers follow them. A Windows checkout needs git's symlinks turned on (`core.symlinks`, with Developer
  Mode); without them the links arrive as small text files that do not compile.

### Repositories

- cframework is one repo, `codemodify/cframework`. The repo root is the include path,
  so includes read `#include <cframework/concurrency/threads>`.
- Tests, samples and the tutorial have folders of their own at the root, never inside `cframework/` or `impl/`, so a
  build that compiles every `.c` file of an implementation cannot pick up a test.
- Applications have their own repos and depend on a cframework version.
- The lego property comes from the build system compiling only the blocks a program uses, not from repo boundaries.

### Block layout

Specs are `cframework/<name>.h`, or `cframework/<area>/<name>.h` when an area has several, each with its link
without the `.h`; implementations are `impl/<family>/` with the same path.

| Phase | Include | What is in it |
|---|---|---|
| 1 | `<cframework/types>` | the vocabulary: numbers, arrays, lists (types only), strings, errors, `Ensure`, `Deferred`; header-only |
| 1 | `<cframework/runtime>` | `Main`, `Panic`, the common errors |
| 1 | `<cframework/memory>` | the allocator interface and allocators; `NewValue`/`DeleteValue`; `DefineArray` and the array and list functions it makes |
| 1 | `<cframework/strings>` | `StringBuilder`, formatting, `NewCString` |
| 1 | `<cframework/commandline>` | commands, options, generated help |
| 2 | `<cframework/os>` | files and folders |
| 2 | `<cframework/exec>` | starting programs and waiting for them |
| 2 | `<cframework/chrono>` | clocks, sleep |
| 2 | `<cframework/hash/blake3>` | fast content hashing, for the build cache |
| 2 | `<cframework/concurrency/threads>` | Thread |
| 2 | `<cframework/concurrency/locks>` | Mutex, Guarded, Condition, Once (as Go's `sync`) |
| 2 | `<cframework/concurrency/atomic>` | Atomic, apart because of its per-compiler fallbacks |
| 2 | `<cframework/concurrency/channels>` | Channel |
| 2 | `<cframework/concurrency/workers>` | WorkerPool |
| 3 | `<cframework/testing>` | unit tests: `Test`, `Check`, `CheckPanics`; stands in for the runtime in test programs |

Later phases follow the same rule: `concurrency/eventloop`, `concurrency/tasks`, `network/net`, `network/dns`,
`network/tls`, `entropy`, `logs`. Each include's last word is its package's name (section 7, "Reading like Go").
Settings files are the command-line block's.

- `cframework/types` is the vocabulary: header-only, with no implementation to choose between. brick treats any spec
  without an implementation folder that way.
- Anything that allocates lives in or above the memory block. Everything in `cframework/types` is free,
  compile-time, or a view.
- Each error record is defined in exactly one `.c` file; a header-defined record would be copied into every
  file that includes it, and `err == errors.Timeout` would stop working.
- types, runtime and memory are needed by every program, and the build system always includes them. They stay
  separate because their implementations are replaced for different reasons: an RTOS or bare-metal port
  replaces the runtime, a tiny device replaces the allocator implementation.
- Tests mirror the specs under `tests/<path>/` (`tests/concurrency/threads/`), with `program-tests/` and
  `must-not-compile/` folders beside the unit tests; brick runs them all from `tests/`: `brick test`, `brick matrix`.
  The samples, one small program per feature, are in `samples/`, and a ten-step tutorial for C programmers is in
  `tutorial/`; each program is a project of its own, built with `brick build` in its folder.

### Program entry

cframework provides `main`. The application writes `Main`, which takes nothing, as in Go, and asks the `runtime`
package for what C's `main` is handed:

```c
error Main() {
    AllocatorRef allocator = runtime.Allocator();    // the program's first allocator
    stringArrayMC arguments = os.Args();   // the command line, the program's name first
    ...
    return nil;                                      // exit status 0
}
```

cframework's `main`:

1. turns the command line into `string`s: views of the existing bytes on unix; on Windows, the UTF-16
   command line converted to UTF-8 (plain `argv` loses characters outside the local code page)
2. picks the allocator by build mode: the debug allocator in Debug, the system allocator otherwise
3. keeps both for `runtime.Allocator()` and `os.Args()`, then calls `Main`
4. turns the returned `error` into the exit status: `nil` exits with 0; an error prints `error: <text>`
   and exits with 1
5. in Debug, prints the leak report; leaks do not change the exit status

`runtime.Allocator()` is where allocators start, not a way around passing them: a program asks for it at its top and
passes it down, and everything below takes an `AllocatorRef` (section 8). cframework's own blocks never call it.
Settled on 2026-10-28; until then `Main` was handed the allocator and the command line as parameters.

Library builds (for Android and iOS apps, say) leave cframework's `main` out; the library's exported
functions do the setup. To be designed with the build system.

## 5. Platform selection

The **build system** decides the target. It passes defines and picks implementation files. Headers never
inspect compiler macros to guess the platform.

### Defines

| Group | Form | Values |
|---|---|---|
| OS | `cframework_os_<name>` | Go's names: `linux`, `android`, `darwin`, `ios`, `windows`, `freebsd`, `netbsd`, `openbsd`, `dragonfly`, `solaris`, `illumos`, `aix`, `hurd` … |
| OS family | `cframework_os_unix` | every unix-like OS (Go's `unix` build constraint) |
| Architecture | `cframework_arch_<name>` | Go's names: `386`, `amd64`, `arm`, `arm64`, `mips`, `mipsle`, `mips64`, `mips64le`, `ppc`, `ppc64`, `ppc64le`, `riscv64`, `s390x`, `loong64` … |
| ARM version | `cframework_arm_v<n>` | `v5`, `v6`, `v7`, `v8`; 32-bit ARM only |
| Compiler | `cframework_compiler_<name>` | `gcc`, `clang` |
| Byte order | `cframework_endian_<order>` | `little`, `big` |
| Build mode | `cframework_mode_<mode>` | `debug`, `release_safe`, `release_fast`, `release_small` |

As in Go, `android` also defines `linux`, `ios` also defines `darwin`, and `illumos` also defines `solaris`.

### Implementation files

File names carry the platform, Go-style: `thread_unix.c`, `thread_windows.c`, `condition_darwin.c`.
The build system compiles the files that match the target. Each file also checks its own define,
so a file compiled for the wrong platform produces nothing:

```c
#include <cframework/concurrency/threads>

#if defined(cframework_os_unix)

// ... pthread implementation ...

#endif
```

A file that would differ by one line between platforms is split into two files instead of growing `#if` blocks.

### Include guards

`cframework_<block>_<file>_h`, e.g. `cframework_types_h`. Names starting with two underscores are reserved for the compiler and libc.

## 6. The vocabulary (`cframework/types`)

### Numbers

| Type | Meaning |
|---|---|
| `int8` `int16` `int32` `int64` | signed, exact size |
| `uint8` `uint16` `uint32` `uint64` | unsigned, exact size |
| `usize` | unsigned, pointer-sized: lengths, sizes, indexes (`size_t`) |
| `isize` | signed, pointer-sized: offsets and differences that can be negative |
| `float32` `float64` | IEEE-754 |
| `byte` | `uint8` |
| `uintptr` | an integer that can hold a pointer |

When the size does not matter, use `usize` (or `isize` if it can go negative): on every CPU in the matrix it is
the register width, as fast as anything else. When the size matters (wire formats, files, hardware registers),
use the exact types. There is no `uint`: the C libraries disagree on which size is fastest (glibc's
`uint_fast32_t` is 64-bit on x86_64, musl's and mingw's are 32-bit), and they already own the name `uint` as
`unsigned int`.

C's own types are not used in application code. The dialect checker warns, giving the reason:

| Type | Why |
|---|---|
| `int`, `unsigned` | at least 16 bits; really 16 on some microcontrollers |
| `long` | 32-bit on Windows, 64-bit on Linux |
| `short`, `long long` | sizes C leaves loose; the exact types say it |
| `char`, `signed char`, `unsigned char` | `char` is signed on x86 and unsigned on ARM and PowerPC; use `byte` for bytes, `string` for text |

`char` stays inside cframework, where `string` is built; it surfaces only at `NewCString`, the C boundary.

Every integer type has `<type>Min` and `<type>Max`, e.g. `int8Min`, `uint32Max`, `usizeMax`.

### Time

```c
typedef int64 Duration;              // nanoseconds, as in Go
// constants: Nanosecond, Microsecond, Millisecond, Second, Minute, Hour

locks.WaitTimeout(condition, mutex, 500 * chrono.Millisecond);
```

One type for every timeout, sleep and timer, so the unit is visible at each call. The time block builds on it.

### Basics

- `bool`, `true`, `false`: from `<stdbool.h>`; keywords in C23.
- `nil`: the empty pointer.
- `pointer`: a pointer to anything (`void*`).

### Errors

As in Go, an `error` is a value: a pointer to one constant record that carries the error's text.
`nil` means no error.

```c
DeclareError(errors.Timeout);                      // in the header of the block that owns the error
DefineError(errors.Timeout, "timeout");            // once, in one of that block's .c files

error err = LookupChannelReceiveTimeout(results, &result, 500 * chrono.Millisecond);
if (err == errors.Timeout) { ... }
else if (err != nil)   { return err; }         // err->Text is there for the log
```

- Every error is unique without coordination between blocks or applications, because each is its own record.
- Errors are compared with `==`; C cannot `switch` on them.
- Errors are for conditions a correct program must handle. Programmer mistakes (bad arguments, wrong state)
  are caught by `Ensure` and panic (section 9).

Common errors, shared by all blocks:

| Error | When |
|---|---|
| `errors.OutOfMemory` | an allocator could not provide the memory |
| `errors.Timeout` | a wait ended before the thing it waited for |
| `errors.NotSupported` | this platform cannot do it |
| `errors.System` | the OS refused, for a reason with no portable name; the OS's own code is kept for the log |
| `errors.Cancelled` | the task was cancelled while waiting (returned by every waiting call inside a task) |
| `errors.Usage` | the command line was wrong; whoever returns it has already printed what was wrong; `Main` returning it exits with status 2 and nothing more is printed |
| `errors.NotFound` | no such file, folder, program or name |
| `errors.AlreadyExists` | it is there already |
| `errors.PermissionDenied` | the OS does not allow it |
| `errors.NoSpace` | the disk or the quota is full |

The last four are OS errors that several blocks report (files, processes, sockets), so they are shared rather
than defined twice.

Errors that belong to one area live in that area's block, e.g. `errOptionUnknown` in the command-line block and later
`net.ErrConnectionRefused` in sockets.

### Error detail

- **The error says what happened.** Blocks that touch the OS turn OS codes into named errors (`errors.NotFound`,
  `errors.PermissionDenied`, `errors.AlreadyExists`, `errors.NoSpace`, `net.ErrAddressInUse`, `net.ErrConnectionRefused`,
  `net.ErrConnectionReset`, `net.ErrHostUnreachable`, …); each block adds the names it needs. Anything without a portable
  name is `errors.System`.
- **The caller says what it was about**: it knows the path or the address.
- **Only parsers and decoders report detail**, through an optional `Problem` the caller passes (`nil` when not
  wanted). It is a fixed-size buffer: no allocation, and it works when memory has run out.

```c
error err = os.Open(allocator, &file, path, os.ForReading, (FileOptions){0});
if (err == errors.NotFound) { ... }               // the error says what; the caller knows which path

Problem problem = {0};
err = ConfigLoad(config, path, &problem);
if (err == errConfigInvalid) {
    string why = ProblemText(&problem);       // "line 12: mtu 9000 is outside 576-1500"
}
```

- For `errors.System`, the OS's own code (`errno`, `GetLastError`) is kept per thread, or per task inside a task, for
  log lines only, never for program logic.
- Not used: Go-style wrapping (allocates on every failure, fails when memory runs out, replaces `==`), and
  per-thread detail text for every error (an unread earlier detail would show up on a later error).

### References: `xRef`

A pointer to one value. The two letters say what can change: first the pointer, then the value
(`M` mutable, `C` constant), the way a C declaration reads from right to left.

| Name | C | Pointer can change | Value can change |
|---|---|---|---|
| `SessionRefMM`, alias `SessionRef` | `Session*` | yes | yes |
| `SessionRefMC` | `Session const*` | yes | no |
| `SessionRefCM` | `Session* const` | no | yes |
| `SessionRefCC` | `Session const* const` | no | no |
| `SessionRefRef` | `Session**` | for out-parameters | |

A `SessionRef` passes to a `SessionRefMC` parameter without conversion. Your own types get the six names from
one line: `DefineRef(Session);`.

### Arrays: `xArray`

A cframework array is a C array that knows its length. Same letters as references.

```c
typedef struct { int32* Data;        usize Length; } int32ArrayMM;   // pointer can change, values can change
typedef struct { int32 const* Data;  usize Length; } int32ArrayMC;   // pointer can change, values can't
typedef int32ArrayMM const int32ArrayCM;                             // pointer can't change, values can change
typedef int32ArrayMC const int32ArrayCC;                             // pointer can't change, values can't
typedef int32ArrayMM int32Array;
```

- The pair exists for every number type, for `bool`, `pointer`, `char`, `byte` and `string`. Your own types get
  all five array names, `SessionList`, and the functions below, from one line next to the type:
  `DefineArray(Session);`
- `byte`, `char` and `string` have their functions up front. Another built-in type's come from one line in the
  .c file that uses them, `DefineArrayFunctions(uint32);`: eleven functions for each of thirteen types, in every
  file, would cost each compile 1.5 ms with GCC and 5 ms with clang, for nothing.
- Type names put the element first (`uint32Array`, `SessionArrayMC`), and so do the functions
  (`uint32ArrayNew`, `SessionListNew`): one set per element type, written out by `DefineArray`, each a plain
  `static inline` function that the compiler type-checks like any other. A program only gets the code for the
  ones it calls.
- Reading, writing, taking a part and appending are four built-ins, the same for every type, as Go's are: `len`,
  `at`, `part` and `append` (section 7, "Reading like Go").
- An array is two words, passed by value: 16 bytes on 64-bit, 8 on 32-bit.

```c
byte storage[1500];                                     // a plain C array
byteArray buffer = NewArrayOf(byte, storage);           // { storage, 1500 }, no allocation

uint32Array ports = uint32ArrayNew(allocator, 8);       // zeroed, size multiplication checked; DefineArrayFunctions(uint32)

at(ports, 0) = 22;                                      // checked write
uint32 first = at(ports, 0);                            // checked read
at(sessions, 3).Port = 5959;                            // the element itself, checked

byteArray header = part(buffer, 0, 20);                 // part of buffer, same storage, no copy
byteArrayMC view = byteArrayView(buffer);               // writable values -> read-only values
byteArrayMC start = part(view, 0, 4);                   // a part of a read-only array is read-only

for (usize i = 0; i < len(ports); i++) { ... }

uint32ArrayDelete(allocator, &ports);                   // gives the memory back, ports becomes empty
```

The built-ins, for every array, list and string:

| | |
|---|---|
| `len(s)` | how many elements |
| `at(s, index)` | the element, checked, and assignable unless `s` is read-only: `at(ports, 0) = 22`, `&at(ports, 0)` |
| `part(s, from, to)` | the elements from `from` up to `to` of an array or a string: the same storage and the same type |
| `append(&list, value, ...)` | one value or several, all or none: nil, `errors.OutOfMemory` or `memory.ErrFull` |

The functions for `T`, with `TArray` passed by value and `TList` by address:

| | |
|---|---|
| `TArrayNew(allocator, count)`, `TArrayDelete(allocator, &array)` | zeroed elements from the allocator; empty when out of memory |
| `TArrayView(array)` | the same elements, read-only |
| `TArrayCopy(to, from)` | as many as fit, overlapping or not; returns how many |
| `TArrayMCDelete(allocator, &array)` | for read-only arrays that were allocated (`strings.Delete` for strings) |
| `TListNew(allocator, options)`, `TListOf(storage, allocator, options)` | a list, growing from the allocator or starting in storage |
| `TListAppendMany(&list, values)` | an array's elements, all or none: nil, `errors.OutOfMemory` or `memory.ErrFull` |
| `TListView(&list)`, `TListArray(&list)` | the elements, read-only or writable |
| `TListDelete(&list)` | gives the memory back; usable with `Deferred` |

Rules:

- The element type is kept: `at` and `part` give back the type they were given, `append` converts each value as an
  assignment would, and the functions name it. Passing a `uint32Array` where a `byteArray` is expected is a
  compile error, as is any other mix.
- Going from writable to read-only values needs `TArrayView`. The reverse is a compile error.
- A part has the same type as its input: a read-only array's part is read-only, and there is no way to get a
  writable one from it. A list's part is a part of its elements, `part(TListArray(&list), from, to)`; `part` given
  a list stops the build and says so, since a list made from part of another would own nothing.
- `TArrayCopy(destination, source)` copies as many elements as fit (the smaller of the two lengths) and
  returns how many, like Go's `copy`. It never writes past `destination`.
- An index or a range out of bounds panics with the place in the program, since the built-ins are macros and the
  place is the program's own line: `index 5 out of range, length 1` / `main.c:12 in Main`.
- `append` is the built-in that can fail, and its error must be used, as every error must be. An array given to it
  stops the build: it cannot grow.
- Each built-in works out each of its arguments once.
- On function parameters only the second letter matters, because the function gets a copy.
  Signatures use `xArray` or `xArrayMC`.
- `CM` and `CC` fields must be set when the struct is created, so they suit static tables, not objects
  that start zeroed and are filled in later.
- Arrays made with `NewArrayOf` are never deleted; nothing was allocated.

### Lists: `xList`

An array that owns its storage and grows.

```c
SessionRefList sessions = SessionRefListNew(allocator, (ListOptions){.Capacity = 16});   // room for 16 to start
error err = append(&sessions, session);                     // grows when full: nil or errors.OutOfMemory

for (usize i = 0; i < len(sessions); i++) {
    SessionRef s = at(sessions, i);
}
SessionRefArrayMC view = SessionRefListView(&sessions);     // a read-only view of what is in it
SessionRefListDelete(&sessions);                            // the list remembers its allocator
```

- A list starts with the same `Data` and `Length` fields as an array, then its capacity and allocator, so `len`
  and `at` read it as they read an array. `append` and the list functions take its address, and `TListArray` or
  `TListView` hand its elements to whatever takes an array.
- `DefineArray(T)` also creates `TList`, and the references to both: `TArrayRef`, `TListRef` (with the same
  MM/MC/CM/CC letters as any reference), for out-parameters such as `os.ReadDir`'s and `ReadSettings`'.
- Two forms, as for `StringBuilder`: `TListNew(allocator, options)` grows from an allocator;
  `TListOf(storage, allocator, options)` starts in existing storage and moves to the allocator when it no
  longer fits, or stops and reports full when the allocator is `nil`.
- `ListOptions` has the same fields as `StringBuilderOptions`, counted in elements: `Capacity`, `GrowBy`, `Limit`.
- A view taken from a list is invalid once the list grows, because the data moves. In Debug the old storage is
  poisoned and held back, so a stale view reads garbage at once; AddressSanitizer in tests points at the access.

### Strings: `string`

`string` is the read-only char array (`charArrayMC`) under its own name: a view of UTF-8 bytes that
does not own them.

```c
string name = NewStringOf("remote");          // { "remote", 6 }, built at compile time, no allocation
string host = part(url, 8, 20);               // a view into url: no copy, no allocation, checked
if (strings.Equal(name, host)) { ... }          // compares lengths first, then one memcmp
```

- The length is always known; a `0` byte inside the data is just a byte; there is no terminator to forget.
- The characters belong to a literal, an arena or a buffer. A string is valid as long as they are.
- `StringBuilder` owns a `charArrayMM` and an allocator, builds text and hands out `string` views.
- cframework functions that pass a string to the OS add the terminator themselves. For the rare direct C
  call, `NewCString(allocator, s)` returns a `charArray` whose `Data` ends in `\0` (not counted in `Length`);
  free it with `DeleteCString(allocator, &copy)`, which gives back the terminator too, or not at all when it comes
  from an arena.
- On Windows, the implementation converts UTF-8 to UTF-16 at the OS boundary. Applications never see it.
- `StringOfBytes(bytes)` sees bytes (a file's contents, a received packet) as text, and `BytesOfString(text)`
  sees text as bytes: views of the same memory, no copy, no check that the bytes are UTF-8. Calls that take bytes
  have a `String` twin for text: `os.WriteString`, `os.WriteFileString`, `net.SendString`,
  `net.SendStringTo`, `blake3.AddString`, `blake3.OfString`.
- A string that was allocated (`os.Getwd`, a captured output) is given back with
  `strings.Delete(allocator, &text)`.
- Searching and cutting, Go's `strings` under cframework names, all views and none allocating: `strings.HasPrefix`,
  `strings.HasSuffix`, `strings.TrimSpace` (spaces, tabs, line ends), `strings.Index` (-1 when absent), `strings.Contains`, and
  `strings.Cut(text, separator, &before, &after)`, which splits around the first separator and reads lines:

  ```c
  string line;
  for (bool more = true; more;) {
      more = strings.Cut(rest, '\n', &line, &rest);
      ...
  }
  ```

### Building text: `StringBuilder` and formatting

In `cframework/strings`.

```c
string line = strings.Format("{}:{} up {}", FormatString(host), FormatUint(port), FormatDuration(uptime));
os.WriteStdout(strings.Format("{}\n", FormatString(line)));       // printing: strings.Format, then one write
```

- `strings.Format` gives the text in 1 KB of the caller's block, nothing allocated. It lasts until that block ends
  (`strings.Clone` keeps it longer), and a longer text is cut there. A text of any length goes into a builder:

```c
StringBuilder builder = strings.NewBuilder(allocator, (StringBuilderOptions){0});   // grows as needed
strings.Append(&builder, host);
strings.AppendFormat(&builder, ":{} up {}", FormatUint(port), FormatDuration(uptime));
if (strings.Full(&builder)) return errors.OutOfMemory;           // checked once, at the end
string text = strings.Text(&builder);                      // a view, valid until the builder changes
strings.DeleteBuilder(&builder);
```

- A plain value, like a list: the builder itself needs no allocation.
- Two forms. `strings.NewBuilder(allocator, options)` grows from an allocator.
  `strings.NewBuilderOf(storage, allocator, options)` starts in existing storage; when the text no longer fits it
  moves to the allocator, or, with a `nil` allocator, stops and reports full. Most text then never allocates.

  ```c
  byte storage[256];
  StringBuilder line  = strings.NewBuilderOf(NewArrayOf(byte, storage), allocator, (StringBuilderOptions){0});
  StringBuilder fixed = strings.NewBuilderOf(NewArrayOf(byte, storage), nil, (StringBuilderOptions){0});
  ```

- Growth options; the zero value means the defaults:

  ```c
  typedef struct {
      usize Capacity;   // starting room when there is no storage; 0: 64 bytes
      usize GrowBy;     // 0: double when full; otherwise grow by exactly this many bytes
      usize Limit;      // 0: no limit; otherwise never grow beyond this, then report full
  } StringBuilderOptions;
  ```

  `GrowBy` keeps the peak small on devices with little memory (doubling briefly needs about three times the
  text while it copies). `Limit` bounds text built from outside input, so a peer cannot make it grow without end.
- Appending never fails out loud: when memory runs out the builder remembers it and later appends do nothing,
  so it is checked once (Go's `bufio.Writer` works the same way).
- Formatting uses `{}` placeholders; every value states its type through a wrapper, which the compiler checks.
  A placeholder count that does not match the arguments, or a lone brace, panics, and the format is checked before
  anything is written. `{{` and `}}` write literal braces. No `printf`. The same formatting drives logging and
  printing.
- The format must be a literal: text that came from outside can never become a format.
- Other blocks add their own wrappers through a custom format value: a function that writes into the builder, and
  the value it needs (`FormatTime` in the time block; later `FormatAddress` for sockets).
- Parsing text into values, also in `cframework/strings`: `strconv.ParseInt`, `strconv.ParseUint` (decimal), `chrono.ParseDuration`
  (Go's syntax, exactly), `strconv.ParseBool` (`true` / `false`). Each returns `nil`, `strconv.ErrSyntax` (not the expected form)
  or `strconv.ErrRange` (does not fit), and leaves the value alone on an error.
- `FormatError(nil)` writes `nil`.

| Wrapper | Writes |
|---|---|
| `FormatString(s)` | the string |
| `FormatInt(n)`, `FormatUint(n)` | any signed or unsigned integer, in decimal |
| `FormatHex(n, digits)` | hexadecimal, zero-padded to `digits` |
| `FormatFloat(x, decimals)` | a float with a fixed number of decimals |
| `FormatBool(b)` | `true` / `false` |
| `FormatDuration(d)` | exactly as Go writes durations: `1.5s`, `250ms`, `2h3m0s`, `1.1µs` |
| `FormatError(err)` | the error's text |
| `FormatBytes(array)` | the bytes in hexadecimal, separated by spaces: `0a 1b ff`; writable or read-only arrays |

### Callbacks

Always a named type, never function-pointer syntax in application code:

```c
typedef error (*ThreadCode)(pointer context);
```

## 7. Naming

Every block's functions are called through a package, as in Go: `strings.NewBuilder(...)`, `net.Bind(...)`,
`chrono.Now()`. Agreed on 2026-10-24.

| What | Rule | Examples |
|---|---|---|
| Packages | lowercase, one per block, named as Go's where C allows; called as `package.Name(...)` | `strings`, `net`, `chrono`, `os` |
| Names in a package | Go's: PascalCase, and no repeating of the package | `threads.New`, `os.Open`, `strings.Text`, `net.Bind` |
| The function behind a name | `cframework_<package>_<Name>`, declared in the block's header with its documentation; the package is a constant table of these at the end of the header | `cframework_net_Bind` |
| Built-ins | macros, kept only for what needs the compiler's view of the source: a literal's length, a C array's length, the caller's file and line, a type | `len`, `at`, `part`, `append`, `NewStringOf("text")`, `NewArrayOf(byte, storage)`, `NewValue(allocator, Session)`, `Ensure`, `Panic`, `Deferred`, `Define...`, `BytesOf`, `Formatted` |
| Defines | `cframework_<group>_<name>`, lowercase | `cframework_os_linux`, `cframework_mode_debug` |
| Number and vocabulary types | lowercase | `int32`, `usize`, `byte`, `string` |
| Object types | PascalCase; types cannot go into a package, so they keep their full names | `Thread`, `StringBuilder`, `Session` |
| Derived types | element first, then `Ref` / `Array` and the letters | `SessionRefMC`, `uint32ArrayMC` |
| Functions per type | the type's name, then what they do; written by `Define...` | `SessionArrayNew`, `byteListDelete`, `JobChannelSend` |
| Constructors | `New` first | `threads.New(...)`, `net.NewSocket(...)` |
| Destructors | `Delete` first; take the address of the reference and set it to `nil` | `threads.Delete(&thread)`, `net.DeleteSocket(&socket)` |
| File-level declarations | `Define` first; `Declare` for what a header announces and a .c file defines | `DefineRef(Session)`, `DefineArray(Session)`, `DeclareError(errors.Timeout)`, `DefineError(errors.Timeout, "timeout")` |
| Contract checks | `Ensure`; not `Assert`, because C's `assert` vanishes in release builds and ours does not | `Ensure(thread != nil)` |
| Struct fields | Go-style: public PascalCase, private camelCase | `options.Name`, `buffer.Data`, `err->Text`; private `houseKeeping` |
| Operations | the package, then the object first, like Go's `thread.Wait()` | `threads.Wait(thread)`, `net.Send(socket, ...)` |
| Constants | in their package, without the package's word: read anywhere, compared with `==`, used in file-level initializers; not in `case` labels | `os.ForReading`, `os.KindDir`, `net.Udp`, `net.IPv4`, `eventloop.SignalTerminate`, `exec.OutputCapture` |
| Durations | in `chrono` | `5 * chrono.Minute`, `20 * chrono.Millisecond` |
| Errors | in their package, `Err` first, as in Go; the ones several packages share in `errors`; a program's own with `DeclareError` | `net.ErrAddressInUse`, `os.ErrNotADir`, `errors.NotFound`, `errors.Timeout`; `errBuildFailed` |
| Value wrappers for formatting | `Format<Type>`, outside the packages, since every package's values meet in one format | `FormatString`, `FormatDuration`, `FormatAddress` |

| Include | Package | Include | Package |
|---|---|---|---|
| `types` (the errors several packages share) | `errors` | `concurrency/channels` | `channels` |
| `memory` | `memory` | `strings` | `strings` |
| `chrono` | `chrono` | `concurrency/threads` | `threads` |
| `concurrency/locks` | `locks` | `concurrency/workers` | `workers` |
| `concurrency/eventloop` | `eventloop` | `network/net` | `net` |
| `network/dns` | `dns` | `concurrency/tasks` | `tasks` |
| `os` | `os` | `exec` | `exec` |
| `path/filepath` | `filepath` | `strconv` | `strconv` |
| `hash/blake3` | `blake3` | `commandline` | `commandline` |
| `testing` | `testing` | `concurrency/atomic` | `atomic` |
| `logs` | `logs` | `entropy` | `entropy` |

- The names avoid the C library's and the OS's: `time`, `clock`, `log`, `random`, `socket`, `signal`, `sync` are
  functions there, so the packages are `chrono`, `net`, `locks`, and later `entropy` and `logs`.
- A local variable named like a package hides it inside its scope, as in Go; such locals are renamed
  (`ProcessRef child`, not `ProcessRef process`, which is why the process package is `exec`).
- Macros live inside cframework. Application code does not define its own.
- What works on a type is a function per type, not a macro for any type: `DefineArray(Session)` writes
  `SessionArrayNew`, `SessionListNew`, ...; `DefineChannel(Job)` writes `JobChannelNew`, `JobChannelSend`, ...;
  the `atomic` package has one function per type (`atomic.AddUint64`, `atomic.LoadBool`). They are
  `static inline`, so the compiler checks every argument's type, and only what is called becomes code. The four
  built-ins are the exception, as they are in Go: `len`, `at`, `part` and `append` work on any array, list or
  string, and give back the type they were given, so a mix of types still fails where the result is used.

### How constructors report failure

- A constructor that can only fail by running out of memory or OS resources returns the reference;
  `nil` (or an empty array) means `errors.OutOfMemory`.
- A constructor that can fail for other reasons returns an `error` and hands the object back through an
  out-parameter.

```c
ThreadRef thread = threads.New(allocator);              // can only run out
if (thread == nil) return errors.OutOfMemory;

SocketRef socket;
error err = net.NewSocket(allocator, &socket, ...);       // address in use, permission denied, ...
if (err != nil) return err;
```

### Reading like Go

Settled on 2026-10-28, so that someone who knows Go reads cframework without learning much. Written as each is
designed; until then the rest of this document describes what is there today.

- **`error Main()`** takes nothing; `runtime.Allocator()` and `runtime.Arguments()` give what C's `main` is handed
  (section 4, "Program entry"). Written.
- **An include's last word is its package's name**, as with Go's import paths, and the packages take Go's names
  where C lets them. Settled on 2026-11-03:

  | Include | Package | Was |
  |---|---|---|
  | `<cframework/strings>` | `strings` | `<cframework/text>` |
  | `<cframework/strconv>` | `strconv`: `ParseInt`, `ParseUint`, `ParseBool`, `ErrSyntax`, `ErrRange` | in `strings` |
  | `<cframework/os>` | `os` | `<cframework/filesystem>`, package `files` |
  | `<cframework/path/filepath>` | `filepath`: `Base`, `Dir`, `Ext`, `IsAbs`, `Join` | `paths`, in the filesystem block |
  | `<cframework/exec>` | `exec` | `<cframework/process>` |
  | `<cframework/chrono>`, `<cframework/logs>`, `<cframework/entropy>` | the same | `<cframework/time>`, `log`, `random` |
  | `<cframework/hash/blake3>` | `blake3` | `<cframework/hash>` |
  | `<cframework/concurrency/channels>`, `locks`, `tasks`, `threads`, `workers` | the same | `channel`, `sync`, `task`, `thread`, `workerpool` |
  | `<cframework/network/net>` | `net` | `<cframework/network/socket>` |

  The rest keep their names: `types`, `runtime`, `memory`, `commandline`, `testing`, `concurrency/atomic`,
  `concurrency/eventloop`, `network/dns`. Go's `os/exec` cannot be copied: `cframework/os` is the link to `os.h`, and
  a folder beside it cannot have the same name. `time`, `log`, `sync` and `rand` are C library functions, so those
  packages are `chrono`, `logs`, `locks` and `entropy`.
- **Go's names in `os`, `filepath`, `strconv` and `exec`**, settled on 2026-11-03:
  - `os.ReadFile`, `os.WriteFile`, `os.WriteFileString` (were `ReadWhole`, `WriteWhole`, `WriteWholeString`);
    `os.Open`, `Close`, `Read`, `Write`, `WriteString`, `Sync`, `Rename` and `SameFile` keep their names;
    `os.Stdin()`, `os.Stdout()`, `os.Stderr()` (`StandardInput` and its two siblings); `os.Stat` (`Info`).
  - `os.ReadDir`, giving a `DirListing` of `DirEntry`s, freed with `os.DeleteDirListing` (`ReadFolder`);
    `os.MkdirAll` (`NewFolder`, which already made the missing folders above); `os.RemoveAll` (`RemoveTree`);
    `os.Getwd` (`CurrentFolder`). `os.Remove` takes a file or an empty folder, as Go's does; it replaces `Remove`
    and `RemoveFolder`.
  - `Dir` stands for folder in every name, as in Go: `os.KindDir`, `os.ErrNotADir`, `os.ErrIsADir`,
    `os.ErrDirNotEmpty`, `ProcessOptions.Dir`, `testing.TempDir()`. The prose still says folder.
  - `os.Args()` (`runtime.Arguments()`, which goes) and `os.LookupEnv` (`exec.EnvironmentValue`), which already
    answers whether the variable is set and gives its value.
  - `filepath.Dir`, `Ext`, `IsAbs` (`paths.Folder`, `Extension`, `IsAbsolute`), and `filepath.Join(allocator, a, b)`,
    which was brick's own.
  - `exec.LookPath` (`FindProgram`). `chrono.ParseDuration` stays, as Go's is `time.ParseDuration`.
- **Printing**: `os.WriteStdout(text)` and `os.WriteStderr(text)` write the text as it is; theirs are the only errors
  a program may ignore, as Go programs ignore `fmt.Println`'s. They return the same pointer as `error` under a type
  without the must-use mark, so `err = os.WriteStdout(…)` still works. Formatting stays in `strings`:
  `strings.Format("port {}", …)` gives a `string` whose bytes, at most 1 KB, live in the caller's block, so nothing
  is allocated; the builder's form is `strings.AppendFormat(&builder, "port {}", …)`. Both take the format and its
  values directly, as Go's `Sprintf` does: they are macros of those names, which claim them as the built-ins claim
  theirs, and pass `Formatted(…)` on to the function behind. A longer text is cut at 1 KB, since its length can come
  from input; the string lasts until the end of the block it was made in, and `strings.Clone` keeps it longer.
  `logs.Write` still takes `Formatted(…)`. Whether values find their format by their type, without `FormatInt` and
  the like, is still to try.
- **`net.Dial` and `net.Listen`**, as Go's, settled on 2026-11-03:
  `net.Dial(allocator, net.Tcp, "relay.example.com:5959", &socket)` makes the socket and connects it; a name is
  looked up with `dns.Lookup`, and its addresses are tried in order. `net.Listen(allocator, net.Tcp, ":5959",
  (ListenOptions){}, &socket)` makes the socket, binds it and, for TCP, listens; `":5959"` is every interface, IPv4
  and IPv6, and `ListenOptions.Backlog` 0 is the OS's usual. The old `net.Listen(socket, backlog)` is folded into
  it. `net.NewSocket`, `Bind` and `Connect` stay, for a socket set up by hand.
- **Built-ins, as Go's**: `len`, `at` (checked, and assignable), `append` and `part` for every array, list and
  string; maps from `DefineMap(K, V)` with `len`, `get`, `set` and `delete`. A package cannot do this in C: its
  functions return one type, and macros have no namespaces. Checked: none of these names clashes with the C library
  headers of Linux (glibc, musl), Windows, macOS or FreeBSD, nor with cframework's own code. Written for arrays,
  lists and strings (section 6, "Arrays"); they replace the functions per type that did the same (`TArrayAt`,
  `TArrayPart`, `TListAt`, `TListAppend` and their read-only forms) and `strings.Part`. `append` takes several
  values as Go's does, all or none. `part` takes arrays and strings, and a list's part is its elements',
  `part(TListArray(&list), from, to)`: the macro sees a list's type, and C has no way to name that list's array
  type from it, short of a field in every array that breaks their `{data, length}` initializers. Maps are still
  to design.
- **Readers and writers**: `io.Reader`, `io.Writer`, `io.Copy`, and `bufio`'s scanner for lines, implemented by
  files, sockets, builders, TLS and websocket. To design.
- **String literals** are written `NewStringOf("hello")`, or `S("hello")`, its short form: cframework's one alias,
  kept on purpose. Either is a view of the literal's own bytes: nothing allocated, never deleted, as with `NewArrayOf`,
  the length worked out at compile time; a pointer stops the build ("a pointer does not know its length"). As
  everywhere, `New…Of` builds over storage that exists and `New…` allocates; the allocated copy of a string is
  `strings.Clone(allocator, text)`, given back with `strings.Delete`. A call cannot take a bare `"hello"`: C hands it
  over as a pointer, without its length, and the macro that could still see the array would have to carry the
  function's own name, claiming that name in every file. Written.
- **Pinned, to come back to**: tasks on a default event loop, with `select` and a `WaitGroup`; errors that carry
  context, as with Go's `%w` and `errors.Is`.

## 8. Memory

Anything that allocates takes an `Allocator` explicitly (Zig's rule: no hidden allocations). The first one comes from
`runtime.Allocator()`, which a program calls at its top and passes down; no block of cframework's calls it (section 4,
"Program entry").
cframework does not write its own general-purpose `malloc`; the libc ones are tuned and hardened.

| Allocator | What it is for |
|---|---|
| system | wraps libc `malloc` |
| arena | allocation is a pointer bump; one call frees everything. One arena per session or request. |
| pool | fixed-size blocks, constant time, no fragmentation. Connections, sessions. |
| fixed buffer | hands out memory from a static array, no heap at all. The smallest devices. |
| debug | guard bytes around each block, freed memory poisoned and held back, leak report with file and line, "fail the Nth allocation" for out-of-memory tests |

```c
ArenaRef arena = memory.NewArena(memory.System());
AllocatorRef allocator = memory.ArenaAllocator(arena);
SessionRef session = NewValue(allocator, Session);     // zeroed
...
memory.DeleteArena(&arena);                              // everything from this arena, in one call
```

- Memory always comes back zeroed (Go's "zero value").
- Size arithmetic (`count * size`) is checked; an overflow is reported as `errors.OutOfMemory`.
- `NewValue(allocator, T)` is paired with `DeleteValue(allocator, &ref)`, which frees and sets `ref` to `nil`.
- Constructors of objects that hold OS resources take an allocator for their own record:
  `threads.New(allocator, ...)`, `locks.NewMutex(allocator)`, `JobChannelNew(allocator, ...)`. The OS resource itself
  (thread stack, descriptor, `HANDLE`) is managed by the OS.
- Objects with their own constructor remember the allocator they came from, so `threads.Delete(&thread)`
  needs no allocator. Plain structs from `New` and arrays (two-word views) have no room for one, so
  `DeleteValue(allocator, &ref)` and `byteArrayDelete(allocator, &array)` take it.

### The `Allocator` interface

Application code only uses the `New…` / `Delete…` calls. Underneath, every allocator is the same small
interface, so anyone can write one:

```c
typedef struct {
    string File;
    int32  Line;
    string Function;
} AllocationSite;        // where an allocation or a free was made; the macros pass it only in Debug

typedef pointer (*AllocateCode)(pointer context, usize size, usize alignment, AllocationSiteRefMC site);
                                       // zeroed memory; nil: out of memory
typedef bool    (*ResizeCode)(pointer context, pointer memory, usize size, usize newSize, usize alignment,
                              AllocationSiteRefMC site);
                                       // in place only; false: the caller allocates and copies
typedef void    (*FreeCode)(pointer context, pointer memory, usize size, usize alignment, AllocationSiteRefMC site);

typedef struct {
    AllocateCode      Allocate;
    ResizeCode        Resize;
    FreeCode          Free;
    AddCleanupCode    AddCleanup;      // optional: only allocators that free in bulk (arenas)
    RemoveCleanupCode RemoveCleanup;   // optional: undoes AddCleanup when an object is deleted first
    pointer           Context;
} Allocator;
```

```c
AllocatorRef system = memory.System();                        // thread-safe, process-wide

ArenaRef arena = memory.NewArena(system);                              // takes blocks from its parent
AllocatorRef perRequest = memory.ArenaAllocator(arena);

PoolRef sessions = NewPool(system, Session, 64);                // Session-sized blocks, 64 per chunk
AllocatorRef sessionAllocator = PoolAllocator(sessions);

static byte memory[64 * 1024];
FixedBuffer fixed = NewFixedBuffer(NewArrayOf(byte, memory));   // no heap at all
AllocatorRef tiny = FixedBufferAllocator(&fixed);
```

- `Free` is told the size: the API always knows it, so arenas and pools keep no header per allocation and the
  debug allocator checks that the right size comes back. It is also told where the free was made, so the debug
  allocator can say "allocated at …, freed at …".
- The debug allocator is the **memory check**: `memory.NewCheck(parent)`, `memory.CheckAllocator(check)`,
  `memory.CheckReport(check)` (prints every block never freed, returns how many),
  `memory.CheckFailAllocation(check, n)` (the n-th allocation from now fails), `memory.DeleteCheck(&check)`.
  `Main` gets one in Debug.
- Objects that hold OS resources register their cleanup with `memory.AddCleanup(allocator, cleanup, object,
  &handle)`; with an allocator that frees in bulk the handle is set, otherwise it stays `nil` and the object is
  deleted explicitly. `memory.RemoveCleanup(allocator, handle)` undoes it when the object is deleted first.
- `memory.ErrFull`: a list or builder reached its `Limit`, or its storage is full and it has no allocator to move to.
- `Resize` works only in place; growing a list falls back to allocate, copy, free, written once in the list.
- Alignment is explicit: `NewValue(allocator, T)` passes T's alignment.
- The allocation site is passed only in Debug.
- The system and debug allocators are thread-safe. Arenas, pools and fixed buffers belong to one thread; in
  Debug, using one from another thread panics.

### Scoped cleanup: `Deferred`

```c
error LoadConfig(AllocatorRef allocator, string path) {
    Deferred(os, Close) FileRef file = nil;
    error err = os.Open(allocator, &file, path, os.ForReading, (FileOptions){0});
    if (err != nil) return err;          // file is still nil: nothing to delete
    ...
    return nil;                          // os.Close(&file) runs here, and at every other exit
}

ThreadRef StartResolver(AllocatorRef allocator) {
    Deferred(threads, Delete) ThreadRef thread = threads.New(allocator, ResolveHost, nil, (ThreadOptions){0});
    if (!Configure(thread)) return nil;  // deleted on the way out
    return Take(&thread);                // handed to the caller: thread becomes nil, nothing is deleted
}

Deferred(memory, DeleteArena) ArenaRef request = memory.NewArena(allocator);   // everything for this request, gone at the closing brace
```

- The cleanup runs at every exit of the variable's scope: `return`, `break`, `continue`, the end of the block.
- `Delete` functions take the address of the reference and ignore `nil`, which is exactly what the cleanup is
  called with.
- `Take(&ref)` returns the value and sets the variable to `nil` (Rust's `Option::take`), to hand an object
  out of the scope.
- A `Deferred` variable is set where it is declared, at least to `nil`; the dialect checker warns otherwise.
- Cleanups run in reverse order of declaration. They do not run on `Panic`. Inside tasks they run as usual,
  because cancellation unwinds through ordinary returns.
- No run-time cost: the compiler inserts the calls.

### OS resources and arenas

An object that holds an OS resource (thread, mutex, condition, event loop, and later socket, file) registers its
cleanup with the arena it was created from. `memory.DeleteArena` runs those cleanups, newest first, then frees
the memory. Deleting the object explicitly first removes its cleanup, so nothing is closed twice.

```c
memory.DeleteArena(&session->arena);      // closes the session's sockets and timers, then frees everything
```

The same approach as Apache's (`apr_pool_cleanup_register`) and nginx's (`ngx_pool_cleanup_add`) memory pools.
Objects from the system allocator are deleted explicitly; the debug allocator's leak report catches any that are not.

## 9. Safety

| Rust prevents | cframework | Cost |
|---|---|---|
| Out-of-bounds access | arrays carry their length; `at` and `part` check | one compare; compiled out in the fast modes |
| Use-after-free, double free | arenas and pools; `Delete` sets the reference to `nil`; the debug allocator; AddressSanitizer in tests | none in release |
| Reading uninitialized memory | allocators return zeroed memory | a memset, often free |
| Ignored errors | functions returning `error` are marked must-use (`warn_unused_result`) | none |
| Null arguments | `Ensure` checks at run time; no non-null attribute, because GCC may then delete the function's own `nil` checks | one compare |
| Integer overflow in sizes | checked inside allocators and array functions | one check per allocation |
| Data races | threads exchange data through queues; ThreadSanitizer in tests | none |

What C cannot give is compile-time ownership checking. The design makes the dangerous patterns rare and
catches the rest in debug and test builds.

### Contract checks and panics

```c
ThreadRef threads.New(AllocatorRef allocator, ThreadCode code, pointer context, ThreadOptions options) {
    Ensure(allocator != nil);
    Ensure(code != nil);
    ...
}
```

A failed check calls `Panic`, which prints what failed and where, then aborts:

```
panic: code != nil
  thread_unix.c:41 in NewThread
```

**Panics are for programmer mistakes, never for input.** Data from the network, files or the command line
is validated by the code and returns an `error`. Otherwise an attacker could crash the program on purpose.

```c
error PacketReadName(byteArrayMC packet, byteArray name) {
    if (len(packet) < 1) return errPacketTooShort;
    usize nameLength = at(packet, 0);
    if (len(packet) < 1 + nameLength) return errPacketTooShort;
    if (len(name) < nameLength) return os.ErrNameTooLong;
    byteArrayCopy(name, part(packet, 1, 1 + nameLength));
    return nil;
}
```

If one of those checks is forgotten, `at` and `part` still refuse to read past the end.

What can be checked while compiling uses C23's `static_assert`:

```c
static_assert(sizeof(PacketHeader) == 20);    // a wire format must not change size by accident
```

## 10. Build modes

The build system compiles in one of four modes and passes `cframework_mode_<mode>`. Application code never reads it.

| | Debug | ReleaseSafe | ReleaseFast | ReleaseSmall |
|---|---|---|---|---|
| Optimisation | none, full debug info | `-O2` | `-O2` / `-O3` | `-Os` |
| `Ensure` and bounds checks | on | on | off | off |
| Debug allocator | on | off | off | off |

**Programs facing a network should ship as ReleaseSafe.** A check that fails in the field stops the process cleanly, and the
service manager (systemd, procd) restarts it. In ReleaseFast the same bug reads
or writes memory it should not, as in Heartbleed. The cost is typically a few percent CPU. Audited hot loops,
such as crypto, may use unchecked access.

## 11. Enforcement

1. **Types and attributes**: must-use on every spec function that returns an `error`.
2. **Compiler and tests**: warnings are errors in every mode; tests also run on the host under
   AddressSanitizer, UndefinedBehaviorSanitizer and ThreadSanitizer.
3. **Dialect checker** in the build system: a fast scan of application code (not cframework's implementation
   files, which talk to the OS). It warns, naming the problem and the replacement:
   - C's own integer and character types (section 6), `goto`
   - `malloc`, `calloc`, `realloc`, `free`
   - `strcpy`, `strcat`, `sprintf`, `gets`, `strtok`
   - OS headers: `<unistd.h>`, `<windows.h>`, `<pthread.h>`, `<sys/socket.h>` …

   ```
   session.c:42: warning: 'char' is signed on x86 but unsigned on ARM and PowerPC; use byte for bytes, string for text
   ```

   - A justified use is marked once, with its reason, and no longer warns:
     `// cframework:allow char: matches the vendor SDK's API`
   - Debug builds only warn. Release builds fail while any warning is neither fixed nor marked.
   - Compiler warnings are different: they point at real bugs and are errors in every mode.

   The list grows as more patterns turn up.

Also not used: bitfields and unions for reinterpreting bytes (layout differs by compiler and byte order;
use explicit encode and decode), variable-length arrays, the comma operator, octal literals,
`register`, `auto`, assignments inside conditions, K&R declarations.

## 12. The blocks

### Concurrency

cframework offers three models, and the developer picks one per situation:

| Model | How code is written | Typical use |
|---|---|---|
| A: event loop (the foundation) | callbacks and state machines | many connections on one thread, as nginx does |
| B: tasks, Go-style (built on A) | top to bottom; a waiting call lets other tasks run | protocol logic that reads like Go |
| C: threads | top to bottom; a waiting call blocks the thread | blocking work, a thread per connection when there are few |

How they stack:

```
OS threads                 provided by the OS; every program has at least one, the main thread
  └─ EventLoop  (A)        runs on a thread, at most one loop per thread
       └─ Tasks  (B)       run on a loop, many per loop
```

Model C is a thread without a loop; model A is a thread running a loop; model B is a thread running a loop with
tasks on it. The event loop is the foundation for I/O (sockets, timers, signals), not for execution. It needs
no threads itself, so models A and B also work on platforms without threads; model C needs OS threads.
Threads and loops talk through channels and `EventLoopPost`.

A call that waits (socket receive, channel receive, sleep) behaves according to where it runs: on a plain
thread it blocks the thread; inside a task it suspends the task; event-loop code uses its callback form.

Primitives, designed in this order:

| Primitive | Purpose |
|---|---|
| Thread | start and wait |
| Mutex, Condition, Once | low-level synchronisation for what channels do not cover |
| Atomic | lock-free counters and flags; a lock-table fallback for compilers without atomic builtins |
| Channel | Go-style passing of data between threads; sending hands over ownership (the sender's reference becomes `nil`); can wake an event loop |
| EventLoop | one per thread: sockets, timers, signals, wake-ups from other threads |
| WorkerPool | runs blocking work (compiles, DNS, file I/O) on its threads; each finished job comes back on a channel |
| Task | model B, on top of EventLoop |

Semaphore is dropped: channels cover its uses.

#### Thread

```c
typedef error (*ThreadCode)(pointer context);

typedef struct {
    string Name;        // optional; shown in debuggers, `top -H` and crash logs
    usize  StackSize;   // optional; 0 means the platform default
} ThreadOptions;        // the zero value means all defaults

ThreadRef threads.New(AllocatorRef allocator, ThreadCode code, pointer context, ThreadOptions options);
                                                  // starts running at once; nil: out of memory, or the OS
                                                  // cannot start another thread
error     threads.Wait(ThreadRef thread);           // waits until it finishes; returns what code returned
void      threads.Delete(ThreadRefRef thread);      // waits if still running, frees, sets nil
usize     threads.ProcessorCount(void);                   // the processors this process may run on, at least 1
```

```c
error ResolveHost(pointer context) {
    LookupRef lookup = context;
    ...
    return nil;
}

ThreadRef resolver = threads.New(allocator, ResolveHost, lookup, (ThreadOptions){ .Name = NewStringOf("dns") });
if (resolver == nil) return errors.OutOfMemory;
...
error err = threads.Wait(resolver);
threads.Delete(&resolver);
```

- No detached threads: every thread is waited for by its owner, through `threads.Wait`, `threads.Delete` or its
  arena, so a thread never outlives the memory it uses (structured concurrency).
- A panic on any thread ends the whole process; C cannot unwind a single thread.
- Sleeping belongs to the time block, because inside a task it must suspend the task, not the thread.
- Implementations: `thread_unix.c` (pthread), `thread_windows.c` (`_beginthreadex`).

#### Mutex

```c
typedef struct Mutex Mutex;                     // contents private to the implementation

MutexRef locks.NewMutex(AllocatorRef allocator);      // nil: out of memory
void     locks.DeleteMutex(MutexRefRef mutex);
void     locks.Lock(MutexRef mutex);
bool     locks.TryLock(MutexRef mutex);          // false: another thread holds it
void     locks.Unlock(MutexRef mutex);
```

- Not recursive: locking twice from the same thread is a mistake, as in Go and Rust.
- In Debug, locking twice from one thread and unlocking a mutex the thread does not hold panic. Deleting a
  locked mutex panics whenever checks are on (Debug and ReleaseSafe): it costs one try-lock, and destroying a
  locked mutex is undefined behaviour.
- Held briefly, never across a call that waits: inside a task it blocks every task on that thread.
- Implementations: pthread mutex on unix, SRW lock on Windows.

#### Guarded

Data that can only be reached while its lock is held, as with Rust's `Mutex<T>`:

```c
GuardedRef stats = locks.NewGuarded(allocator, sizeof(Stats));   // a zeroed Stats that lives inside the lock

StatsRef s = locks.LockGuarded(stats);                           // the only way to reach the Stats
s->BytesSent += sent;
locks.UnlockGuarded(stats, &s);                                  // unlocks and sets s to nil
```

- After `locks.UnlockGuarded` the reference is `nil`, so a late access fails at once instead of racing.
- `locks.UnlockGuarded` checks the reference is this Guarded's data: unlocking twice, with another pointer, or with
  the data instead of the variable holding it, panics.
- `locks.TryLockGuarded` returns `nil` when another thread holds the lock. Ignoring what either lock call returns
  is a compile error: the lock would be held with nothing to unlock it.
- The lock and the data are one allocation; the data is aligned to 64 bytes, a cache line, which suits any type
  short of page-aligned data and keeps it off its neighbours' line.
- The plain Mutex stays for protecting things that live elsewhere.

#### Condition

```c
ConditionRef locks.NewCondition(AllocatorRef allocator);
void  locks.DeleteCondition(ConditionRefRef condition);
void  locks.Wait(ConditionRef condition, MutexRef mutex);    // unlocks, waits, locks again
error locks.WaitTimeout(ConditionRef condition, MutexRef mutex, Duration timeout);  // nil or errors.Timeout
void  locks.Signal(ConditionRef condition);                  // wakes one waiter
void  locks.Broadcast(ConditionRef condition);               // wakes all waiters
```

- Waiting always happens in a loop that checks the real state; every OS can wake a waiter without a signal.
- A timeout of 0 or less returns `errors.Timeout` at once, still holding the lock. A single wait lasts at most a
  day; a longer timeout ends early like any spurious wake-up, which the loop handles.
- In Debug, waiting without holding the mutex panics.
- Timeouts use the monotonic clock: pthread conditions set to `CLOCK_MONOTONIC` on unix, the relative-timeout
  call on macOS, condition variables over SRW locks on Windows.

#### Once

```c
typedef error (*OnceCode)(void);

static Once socketsReady;                            // the zero value is ready; no allocator

error err = locks.RunOnce(&socketsReady, StartSockets);    // the first caller runs it; the others wait,
                                                     // then all return the same error
```

- Works as a plain zero-filled variable. pthread's once-object cannot be used for that (its initial value is
  not zero on macOS), so unix uses a small state machine; Windows' `InitOnceExecuteOnce` starts from zero.

#### Atomic

Values that several threads touch without a lock: counters, flags (such as the stop flag a thread checks),
reference counts. Plain values with zero value 0, embedded in structs, no allocator.

```c
// types: AtomicInt32, AtomicUint32, AtomicInt64, AtomicUint64, AtomicUsize, AtomicBool, AtomicPointer

// operations, one function per type, as in Go: atomic.LoadUint64, atomic.AddInt32, atomic.SwapBool, ...
atomic.Load<Type>(&value)                                  // read
atomic.Store<Type>(&value, new)                            // write
atomic.Add<Type>(&value, delta)                            // add, return the new value; not for Bool, Pointer
atomic.Swap<Type>(&value, new)                             // write, return the old value
atomic.CompareAndSwap<Type>(&value, expected, desired)     // write only if it still holds expected; true if it did
```

```c
atomic.AddUint64(&worker->BytesSent, sent);                // any thread, no lock
atomic.StoreBool(&worker->Stopping, true);                 // the owner asks the worker to stop
if (atomic.LoadBool(&worker->Stopping)) return nil;        // the worker checks and returns
```

- The value is a private field, so a plain `+=` does not compile; passing a plain integer, or another type's
  atomic, is a compile error.
- Inside, one macro per operation over GCC's and clang's atomic builtins, which accept any size; the functions per
  type are one line each over them.
- 64-bit atomics are always 8-byte aligned (a misaligned one is not atomic on 32-bit CPUs).
- Every operation is sequentially consistent, as in Go: no memory-order parameters. A relaxed variant can
  be added if profiling ever asks for it.

| Toolchain / CPU | Implementation |
|---|---|
| GCC 4.7+, clang | `__atomic` builtins |
| older GCC | a small table of locks inside the implementation |
| a size the CPU cannot handle without a lock (64 bits on MIPS32 and 32-bit PowerPC) | the same lock table, for that size only; GCC's `libatomic` is never needed |

The header picks the backend at compile time, per size, from what the compiler reports about the target;
`cframework_test_fallbacks` forces the lock table for every size. GCC 4.1 – 4.6 have `__sync` builtins, but no
separate tier for them: it would be a third copy of every operation for toolchains from 2011 and earlier.

#### Channel

Go-style passing of data between threads.

```c
DefineChannel(Lookup);                                       // next to the type: the functions below

ChannelRef LookupChannelNew(AllocatorRef allocator, 16);     // carries Lookup references, holds up to 16
void  channels.Delete(ChannelRefRef channel);                // must be empty

void  LookupChannelSend(channel, &lookup);                   // waits while full; lookup becomes nil
error LookupChannelSendTimeout(channel, &lookup, Duration timeout);    // nil or errors.Timeout; nil only on success
error LookupChannelReceive(channel, &lookup);                // waits while empty; nil or channels.ErrClosed
error LookupChannelReceiveTimeout(channel, &lookup, Duration timeout); // nil, errors.Timeout or channels.ErrClosed
void  channels.Close(ChannelRef channel);                    // no more sends; receivers get what is left
```

```c
// event-loop thread
LookupChannelSend(lookups, &lookup);         // lookup is nil on this side from here on

// worker thread
LookupRef lookup;
while (LookupChannelReceive(lookups, &lookup) == nil) {
    Resolve(lookup);
    LookupChannelSend(results, &lookup);
}
```

- Sending hands over ownership: the sender's reference becomes `nil`, so only one thread can reach a message.
- Channels carry references, not copies. A channel records the size of the type it was made for, and each typed
  call checks it whenever checks are on, so a `ChannelRef` handed to the wrong type's calls panics. Anything but
  the address of a reference variable of that type (a number, an array, a constant reference) does not compile.
- A receive that ends in an error leaves the reference `nil`.
- Capacity 0 means hand-over: a send waits until a receiver takes the message.
- FIFO; any number of senders and receivers.
- Go's closing rules: receivers get the remaining messages, then `channels.ErrClosed`; sending on a closed
  channel or closing twice panics; a channel must be empty, with no thread waiting on it, when deleted (close,
  drain, delete).
- A timeout of 0 means "try".
- Inside a task, send and receive suspend the task.
- No `select`: waiting on several things at once is the event loop's job.
- Implementation: a mutex, two conditions and a ring of references; portable, built on the sync block.

#### EventLoop

One loop per thread (`cframework/concurrency/eventloop`). It waits for anything it watches (sockets, timers,
channels, signals) and calls the application's code, which never waits. Written on 2026-10-24 (phase 4, step 2).

```c
EventLoopRef eventloop.New(AllocatorRef allocator);    // nil: out of memory or OS resources
void  eventloop.Delete(EventLoopRefRef loop);           // deletes every watch and timer it still has
error eventloop.Run(EventLoopRef loop);                 // until EventLoopStop, or nothing is left to watch
void  eventloop.Stop(EventLoopRef loop);                // from any thread, or a callback

TimerRef        eventloop.NewTimer(loop, Duration after, Duration every, TimerCode code, pointer context);  // every = 0: once
void            eventloop.ResetTimer(TimerRef timer, Duration after, Duration every);                     // again, from now
ChannelWatchRef eventloop.NewChannelWatch(loop, ChannelRef channel, ChannelCode code, pointer context);    // per message
SignalWatchRef  eventloop.NewSignalWatch(loop, Signal signal, SignalCode code, pointer context);
SocketWatchRef  net.NewWatch(loop, SocketRef socket, Readiness wanted, ReadyCode code, pointer context);  // sockets
void            net.ChangeWatch(SocketWatchRef watch, Readiness wanted);   // eventloop.ReadyToRead, eventloop.ReadyToWrite, both, 0
```

```c
error Main() {
    EventLoopRef loop = eventloop.New(runtime.Allocator());
    if (loop == nil) return errors.OutOfMemory;

    eventloop.NewTimer(loop, 0, 30 * chrono.Second, SendKeepalive, service);       // now, then every 30 seconds
    eventloop.NewSignalWatch(loop, eventloop.SignalTerminate, Shutdown, loop);          // SIGTERM; closing the console on Windows
    eventloop.NewChannelWatch(loop, results, OnLookupDone, service);          // answers from worker threads
    net.NewWatch(loop, service->Socket, eventloop.ReadyToRead, OnPacket, service);
    return eventloop.Run(loop);                                      // until Shutdown calls EventLoopStop
}
```

- **Readiness at the core** ("this socket can be read now"): no buffer is held per idle connection.
  **Level-triggered**, as `select()` and `poll()` are: a watch is told again while it stays ready, so a callback
  that takes only part of what is there loses nothing. One callback per watch, told what is ready as a bit set.
- **On a thread running a loop, waiting calls do not wait**: sockets return `net.ErrWouldBlock`, and the watch says
  when to try again. `net.Connect` starts a connection and returns `net.ErrWouldBlock`; once the watch says
  `eventloop.ReadyToWrite`, a second `net.Connect` gives the outcome. `net.Send` sends what fits, saying how much.
- A loop and its watches are used only from their own thread; only `eventloop.Stop` and channels cross threads.
- **No `EventLoopPost`** for now: channel watches carry work from other threads to the loop, with the message's
  type checked, and need nothing allocated per message. It can come back if a program wants it.
- Callbacks never wait. In Debug, a callback that runs longer than 100 ms is reported on standard error.
- Watches belong to their loop; `eventloop.Delete` deletes them all. Any watch may be deleted inside any callback,
  its own included; one whose event is already in hand for this round is not called.
- A socket has one watch, deleted before the socket (`net.DeleteSocket` panics otherwise); deleting the loop, or the
  socket's arena, deletes the watch and tells the socket.
- **Timers** use the monotonic clock; a late timer runs once, it does not catch up. A timer that has run stays
  until deleted, and `eventloop.ResetTimer` starts it again: a keepalive pushed back by traffic needs no new timer.
- **Channel watches** hand each message to the code, up to 64 per channel per round so a busy channel cannot
  starve the rest, and `nil` once after the channel is closed and empty, after which it no longer keeps the loop
  running. One watch per channel; the channel outlives it.
- **Signals**: `eventloop.SignalTerminate` (SIGTERM; on Windows the console closing, logging off, shutting down),
  `eventloop.SignalInterrupt` (SIGINT; Ctrl-C, Ctrl-Break), `eventloop.SignalHangUp` (SIGHUP; never on Windows). The callback runs on
  the loop, never in a handler. While a signal has a watch it no longer does what it did before; after the last
  watch it does again. One loop in the process watches signals at a time: a second panics. No SIGCHLD: the
  exec block will have its own watch, since a SIGCHLD watch would compete with `exec.Wait`.
- `SIGPIPE` never ends the process: the sockets block suppresses it per call or per socket.

| Platform | Backend |
|---|---|
| Linux, Android | epoll |
| macOS, iOS, FreeBSD | kqueue |
| other unix, and Linux when the fallbacks are tested | poll |
| Windows | readiness from the AFD driver through a completion port, as Rust's mio and wepoll do; not `WSAPoll`, which mishandles failed connections on Windows 10 LTSC 2019 (supported until 2029) |

#### WorkerPool

Threads that run blocking work (compiles, DNS, file I/O) and send each finished job back on a channel. A plain
thread receives from that channel; an event loop watches it with `eventloop.NewChannelWatch`. One way back, before the event
loop exists and after.

```c
typedef void (*WorkCode)(pointer context);   // runs on a pool thread; may block; records its outcome in the context

typedef struct {
    usize  Threads;   // 0: the processors this process may use; at least 2 in every case
    string Name;      // thread names: "compile-1", "compile-2", ...
} WorkerPoolOptions;

WorkerPoolRef workers.New(AllocatorRef allocator, WorkerPoolOptions options);   // nil: out of memory or threads
void  workers.Delete(WorkerPoolRefRef pool);              // finishes the queued work, waits for its threads
error JobChannelRunOn(pool, work, &job, finished);          // DefineChannel(Job): queues work; nil or errors.OutOfMemory
```

```c
err = JobChannelRunOn(compiles, Compile, &job, finished);   // job is nil here until it comes back on `finished`
...
while (JobChannelReceive(finished, &job) == nil) { ... job->Err, job->Output ... }
```

- Built from Thread, Mutex, Condition and Channel: one portable file. No `EventLoopPost`.
- The context is handed over (the caller's reference becomes `nil`) and comes back on `finished`, which must carry
  the context's type: a channel of another type panics in `RunOn`, on the caller's thread.
- A job records its own outcome in its context, so nothing is allocated per job but its place in the queue. On
  `errors.OutOfMemory` the context is still the caller's.
- Work always comes back; it cannot be cancelled midway, because threads are never killed.
- At least 2 threads, so one slow job (a DNS server that does not answer) does not hold up every other.
- Whoever owns `finished` must go on receiving, or give it room for every job; delete the pool before the channels
  it sends on.
- The queue grows as needed and only on the owner's thread, so an arena may be the pool's allocator; deleting the
  arena stops the pool after its queued work.
- Plain threads call blocking functions directly; they do not need a pool.
- Tasks, and plain threads that would rather wait than receive, use `workers.RunAndWait(pool, work, context)`.

#### Task

Model B: Go-style tasks on an event loop (`cframework/concurrency/tasks`, package `tasks`). The code reads top
to bottom; a call that waits lets the loop's other tasks run. Details settled on 2026-10-25.

```c
typedef error (*TaskCode)(pointer context);

typedef struct {
    string Name;        // in Debug reports
    usize  StackSize;   // 0: 64 KB; at least 16 KB
} TaskOptions;

TaskRef tasks.New(EventLoopRef loop, TaskCode code, pointer context, TaskOptions options);  // nil: out of memory
error   tasks.Go(EventLoopRef loop, TaskCode code, pointer context, TaskOptions options);   // nobody waits for it
error   tasks.Wait(TaskRef task);        // from another task: waits until it ends, gives its error
void    tasks.Cancel(TaskRef task);      // every waiting call from now on returns errors.Cancelled
void    tasks.Delete(TaskRefRef task);   // an ended task is freed; a running one is cancelled, and frees itself
void    tasks.Yield(void);               // let the loop's other tasks run
error   workers.RunAndWait(WorkerPoolRef pool, WorkCode work, pointer context);   // blocking work, waited for
```

```c
error RunSession(pointer context) {
    SessionRef session = context;
    error err = net.Connect(session->Socket, session->Address);  // suspends this task; others run
    if (err != nil) return err;
    err = net.SendString(session->Socket, hello, nil);
    if (err != nil) return err;
    return net.Receive(session->Socket, session->Buffer, &reply);
}
```

- **What waits without holding up the loop**: inside a task, every socket call, `chrono.Sleep`, `dns.Lookup`, the
  typed channel calls, `tasks.Wait` and `workers.RunAndWait`. Everything else (files, `exec.Wait`, locks) holds the
  loop's thread as on a plain thread; in Debug a task that keeps it more than 100 ms is reported, as callbacks are.
- **`tasks.Go`** is for tasks nobody waits for, such as one per accepted connection: it frees itself when it ends.
  In Debug an error it returns, other than `errors.Cancelled`, is reported on standard error.
- **Cancellation is sticky**: once a task is cancelled, every waiting call returns `errors.Cancelled` at once, the
  one it waits in now included, so it ends through its normal `return err;` paths and its cleanup cannot hang. It
  cannot send a parting message after being cancelled; a send that would wait does not send, and the message stays
  the sender's. A task cancelled before it ever ran never runs.
- **`workers.RunAndWait`** is the one wait a cancellation does not end: the work runs on another thread and may hold
  the task's memory (its context), so the task waits for it whatever happens.
- **Lifetimes**: `tasks.Delete` frees an ended task, and cancels a running one, which frees itself when it ends.
  `eventloop.Delete` on a loop with tasks left cancels them and lets them end, then frees them. An arena that holds
  the loop frees its tasks without running them again (what they hold from the arena has been closed first); one
  waiting on a channel from elsewhere is taken off it, and one waiting in `workers.RunAndWait` is waited for.
- **Stacks**: 64 KB by default, mapped from the OS with a page below that cannot be touched, so an overflow stops
  at once; Windows uses fibers, whose stacks have their own guard. In Debug the stack is filled first, and a task
  that used more than three quarters of it is reported when it ends.
- **Switching**: a small routine in assembly per CPU (x86, x86-64, 32- and 64-bit ARM, 32- and 64-bit MIPS, both
  PowerPCs, RISC-V, s390x, LoongArch), as Boost.Context and minicoro do: it saves the registers the calling
  convention says a callee keeps, floating-point ones included where the CPU has them. Windows uses fibers. Not
  `ucontext`: removed from POSIX, missing from musl, and a system call per switch in glibc. AddressSanitizer and
  ThreadSanitizer are told about every switch.
- **One thread**: tasks stay on their loop's thread and take turns, switching only at waiting calls, so tasks of
  one loop share data without locks. For more cores, run several loops, one per thread. A task is created on its
  loop's thread.
- `eventloop.Run` returns once every task has ended and nothing else is watched.
- A panic inside a task ends the process, as it does anywhere else.
### Time

Two clocks, kept apart by their types, as in Rust:

```c
typedef struct { int64 nanoseconds; } Instant;   // monotonic: for measuring and deadlines
typedef struct { int64 nanoseconds; } Time;      // wall clock: UTC, since 1970

Instant  chrono.Now(void);
Duration chrono.Since(Instant start);             // how long since start
Duration chrono.Until(Instant deadline);          // how long until deadline; negative once past
Instant  chrono.Add(Instant instant, Duration duration);

Time chrono.WallNow(void);
void chrono.Sleep(Duration duration);                    // the calling thread; inside a task, later, the task
```

```c
Instant deadline = chrono.Add(chrono.Now(), 30 * chrono.Second);
while (chrono.Until(deadline) > 0) { ... }

strings.AppendFormat(&line, "{} connected", FormatTime(chrono.WallNow()));   // 2026-10-24T13:45:07.123456789Z
```

- The monotonic clock never jumps when the system time is changed, so deadlines and measurements use `Instant`;
  the wall clock is for timestamps. A deadline computed from the wall clock, or a `Duration` passed where an
  `Instant` belongs, does not compile.
- The arithmetic is `static inline` and holds at the ends of `int64`: a deadline of "forever" stays forever.
- UTC only, written as RFC 3339 with nine decimals; no time zones until something needs them.

### Filesystem

Files and folders: what the build system needs (reading sources, writing outputs and cache entries, walking
trees, cleaning) and what a daemon needs (configuration, logs, a pid file, `/proc`).

```c
// whole files: the common case
error os.ReadFile(AllocatorRef allocator, string path, byteArrayRef contents);   // free with byteArrayDelete
error os.WriteFile(string path, byteArrayMC contents, FileOptions options);      // replaces atomically
error os.WriteFileString(string path, string text, FileOptions options);

// open files: logs, large files, reading in pieces
error os.Open(AllocatorRef allocator, FileRefRef file, string path, FileOpen how, FileOptions options);
void  os.Close(FileRefRef file);                                 // closes; usable with Deferred
error os.Read(FileRef file, byteArray into, usizeRef count);     // count 0: the end
error os.Write(FileRef file, byteArrayMC data);                  // all of it, or an error
error os.WriteString(FileRef file, string text);
error os.Sync(FileRef file);                                     // on the disk when it returns

// information and folders
error os.Stat(string path, FileInfoRef info);                    // Kind, Size, Modified, Identity
error os.ReadDir(AllocatorRef allocator, string path, DirListingRef listing);   // free with os.DeleteDirListing
error os.MkdirAll(string path, FileOptions options);             // makes missing parents; nil if it is there
error os.Remove(string path);                                    // a file, or a folder that is empty
error os.RemoveAll(string path);                                 // everything inside; nil if not there
error os.Rename(string from, string to);                         // replaces `to` atomically
error os.Getwd(AllocatorRef allocator, stringRef path);          // free with strings.Delete

// the command line and the environment
stringArrayMC os.Args(void);                                     // the program's name first
bool  os.LookupEnv(string name, stringRef value);                // false when it is not set

// paths (cframework/path/filepath): views of the path, nothing asked of the OS; as Go's, without cleaning
string filepath.Base(string path);                               // "src/main.c" → "main.c"
string filepath.Dir(string path);                                // → "src"
string filepath.Ext(string path);                                // → ".c"
bool   filepath.IsAbs(string path);
string filepath.Join(AllocatorRef allocator, string a, string b);   // one `/` between; free with strings.Delete
```

```c
byteArray contents;
error err = os.ReadFile(allocator, NewStringOf("/etc/gatewayd.conf"), &contents);
if (err == errors.NotFound) { ... }
string text = StringOfBytes(contents);
...
err = os.WriteFileString(credentials, text, (FileOptions){ .Permissions = os.PermissionsPrivate });
```

- **Scope.** Left out until something needs them: file locking, creating links, watching for changes, memory
  mapping, temporary-file calls. Never: changing the current folder, which belongs to the whole process and
  would race between threads; the exec block gives programs a working folder instead.
- **`os.WriteFile` replaces atomically**: it writes a new file next to the target and renames it over, so other
  programs, and a crash, see the old contents or the new, never a part. It is not flushed to the disk; `os.Sync`
  on an open file is for that.
- **Paths** use `/` and UTF-8 on every OS and are at most 4 KB (`os.ErrNameTooLong`). An empty path, or one with a
  zero byte inside, names no file (`errors.NotFound`).
- **Opening**: `os.ForReading`, `os.ForWriting` (creates it, or empties it), `os.ForAppending` (creates it if
  missing; every write goes at the end), `os.ForWritingNew` (`errors.AlreadyExists` if it is there).
- **Permissions** for new files and folders, ignored on Windows: `os.PermissionsDefault` (0644, folders 0755),
  `os.PermissionsPrivate` (0600 / 0700, for keys and credentials), `os.PermissionsExecutable` (0755).
- **`FileInfo`**: `Kind` (file, folder, link, other), `Size`, `Modified` (a `Time`), `Identity` (device and inode;
  volume and file index on Windows), the same while a file is renamed or changed. With size, time and identity
  the build cache skips unchanged files without hashing them, as git's index does. `os.Stat` follows links;
  `os.ReadDir` reports links as links.
- **`os.ReadDir`** reads one level, sorted by name byte by byte so builds are reproducible, without `.` and `..`.
  Walking a tree is the caller's loop.
- **Bytes or text**: `os.WriteFile` and `os.Write` take read-only bytes, and their `String` twins take text.
  `BytesOf(x)` sees any array, list or string of one-byte elements as read-only bytes; wider numbers do not
  compile, since they need an encoding first.
- **Errors**: the shared `errors.NotFound`, `errors.AlreadyExists`, `errors.PermissionDenied`, `errors.NoSpace`, and this block's
  `os.ErrNotADir`, `os.ErrIsADir`, `os.ErrDirNotEmpty`, `os.ErrNameTooLong`; anything else is `errors.System`.
- Open files are unbuffered; a file from an arena is closed when the arena is deleted.
- `os.Stdin()`, `os.Stdout()` and `os.Stderr()` are the process's own, as open files for
  `os.Read` and `os.Write`, usable from any thread and never deleted (deleting one panics). Unbuffered too: build
  the text first, then write it in one call.
- Implementations: `filesystem.c` (the errors and paths, for every platform), `filesystem_unix.c`.

### Process

Starting programs and waiting for them: the build system runs compilers in parallel, shows what they print, and
gives test runs a time limit.

```c
typedef struct {
    stringArrayMC Arguments;     // the program first: {"gcc", "-c", "main.c"}; without a `/`, found through PATH
    string        Dir;           // the folder it runs in; empty: this process's
    stringArrayMC Environment;   // "NAME=value" entries added to, or replacing, the inherited ones
    ProcessOutput Output;        // exec.OutputInherit (the zero value), exec.OutputCapture, exec.OutputDiscard,
                                 // exec.OutputCaptureSeparately
    usize         OutputLimit;   // the most bytes of captured output kept; 0: 4 MB
} ProcessOptions;

typedef struct {
    int32  ExitCode;   // 0 to 255; 128 + the signal when a signal ended it
    int32  Signal;     // what ended it on unix; 0 when it exited
    string Output;       // standard output and error together, in the order written; free with strings.Delete
    string ErrorOutput;  // standard error, when captured separately
} ProcessResult;

error exec.New(AllocatorRef allocator, ProcessRefRef process, ProcessOptions options);    // starts it
error exec.Wait(ProcessRef process, ProcessResultRef result);
error exec.WaitTimeout(ProcessRef process, Duration timeout, ProcessResultRef result);    // errors.Timeout
void  exec.Stop(ProcessRef process);        // ends it at once; from any thread
void  exec.Delete(ProcessRefRef process);   // stops it if still running, collects its end, frees
error exec.Run(AllocatorRef allocator, ProcessOptions options, ProcessResultRef result); // start, wait, delete
error exec.LookPath(AllocatorRef allocator, string name, stringRef path);
```

```c
string command[] = { NewStringOf("gcc"), NewStringOf("-c"), NewStringOf("main.c") };
ProcessResult result;
error err = exec.Run(allocator, (ProcessOptions){
    .Arguments = stringArrayView(NewArrayOf(string, command)),
    .Output    = exec.OutputCapture,
}, &result);
if (err != nil) return err;                 // it could not be started, or not waited for
if (result.ExitCode != 0) { ... }           // it ran and failed: result.Output says why
strings.Delete(allocator, &result.Output);
```

- **A wait is not an error when the program fails**: `exec.Wait` returns `nil` whatever the exit code, which is
  in the result. Its errors are about the waiting: `errors.Timeout`, or `errors.OutOfMemory` when captured output could
  not be kept (the exit code is still set).
- **Output**: inherited by default, as on a terminal; captured, standard output and error come as one stream in
  the order written, so a compiler's messages read as it printed them; or discarded. Captured output beyond
  `OutputLimit` is read and dropped, so a runaway program cannot use up memory, and never blocks writing.
- **Captured apart**, `exec.OutputCaptureSeparately` keeps standard error in `ErrorOutput`: brick's program
  tests need to know which stream a message went to.
- **Input** is always the null device, never inherited: jobs running in parallel never fight over the terminal.
- **Parallel jobs** for now: a thread per running job, each waiting. The event loop will watch processes in
  phase 4.
- **Nothing is left behind**: deleting a running process, or the arena it came from, stops it and collects its
  end, so there are no orphans and no zombies. `exec.Stop` is a hard stop (`SIGKILL`, `TerminateProcess`);
  asking a program to finish first can come when something needs it.
- **Finding programs**: a name without `/` is looked for in PATH, as the shell does: `errors.NotFound` when it is
  nowhere, `errors.PermissionDenied` when it is there but cannot be run. `exec.LookPath` gives the same answer, so the
  build system finds its compilers once.
- **Environment**: inherited, with the options' entries added or replacing; for example `LANG=C`, so compiler
  messages are always in English. `os.LookupEnv(name, &value)` reads one of this process's own variables as
  a view, with no allocation; brick needed it first, for `HOME` and `XDG_CACHE_HOME`. cframework never changes its
  own environment.
- A zero byte in an argument, the folder or an entry gives `errors.NotSupported`: the OS would cut it short there.
- Only standard input, output and error reach the program; every other file of this one stays here.
- A process object is used from one thread, except `exec.Stop`, which any thread may call.
- Implementation: `process_unix.c`; Windows later.

### Hash

Content hashing for the build cache: whether a source, a flag or an output changed, and what a cache entry is
called.

```c
typedef struct { byte Bytes[32]; } Hash;

Hasher hasher = blake3.NewHasher();          // a plain value, about 1.9 KB, on the stack; no allocator
blake3.AddString(&hasher, flags);            // text; blake3.Add takes bytes
blake3.Add(&hasher, source);
Hash key = blake3.Finish(&hasher);     // more may still be added afterwards

Hash  blake3.Of(byteArrayMC data);   Hash blake3.OfString(string text);          // in one call
error blake3.OfFile(AllocatorRef allocator, string path, HashRef hash);  // in pieces: 16 KB of stack
bool  blake3.Equal(Hash a, Hash b);
strings.AppendFormat(&name, "cache/{}", FormatHash(key));              // 64 lowercase hex digits
```

- **BLAKE3, 256 bits**, as ccache, Buck2 and Zig's build cache use: cryptographic, so a cache shared between
  machines cannot be fed crafted collisions, and the same on every CPU and byte order.
- Portable C, from the specification and its public-domain reference implementation; about 0.6 to 0.9 GB/s on
  one x86-64 core, far below what a compile costs. Versions for SIMD instructions can come if profiling asks.
- Checked against BLAKE3's test inputs (byte i is i % 251) at 30 lengths across chunk and tree boundaries, on
  every CPU the matrix runs, big-endian included.
- Not now: keyed hashing, key derivation, longer output, and a fast hash for tables (that comes with maps).
- `blake3.OfFile` takes an allocator for the open file's record: anything that allocates says where from.
- Implementation: `hash.c`, one file for every platform.

### Sockets

UDP and TCP over IPv4 and IPv6, addresses, and the machine's network interfaces (`cframework/network/net`).
Settled on 2026-10-24.

```c
Address relay;
error err = net.ParseAddress(NewStringOf("192.0.2.1:5959"), &relay);   // "[2001:db8::1]:5959", "[fe80::1%eth0]:5959"
SocketRef socket;
err = net.NewSocket(allocator, &socket, net.Udp, net.IPv6);        // dual-stack: reaches IPv4 too
net.SetTimeouts(socket, 5 * chrono.Second, 5 * chrono.Second);             // never fails: no error to check
err = net.SendTo(socket, packet, relay);
err = net.ReceiveFrom(socket, buffer, &count, &from);             // errors.Timeout after 5 seconds of nothing
strings.AppendFormat(&line, "from {}", FormatAddress(from));         // RFC 5952's shortest form
net.DeleteSocket(&socket);

// TCP as Go's: one call each, from "host:port"; a name is looked up with dns.Lookup
err = net.Dial(allocator, net.Tcp, NewStringOf("relay.example.com:5959"), &relay);
err = net.Listen(allocator, net.Tcp, NewStringOf(":5959"), (ListenOptions){}, &listener);   // every interface

error net.Bind(socket, address);   error net.Connect(socket, address);   // a socket set up by hand
error net.Accept(listener, allocator, &accepted, &from);
error net.Send(socket, data, &sent);       error net.Receive(socket, into, &count);   // TCP, connected UDP; SendString for text
error net.LocalAddress(socket, &address);  // after binding to port 0
error net.ReadInterfaces(allocator, &listing);   // name, index, up, loopback, MTU, MAC, addresses with prefixes
```

- **`net.Dial` and `net.Listen`, as Go's** (settled on 2026-11-03, section 7): "host:port" to a connected or a
  listening socket. The host is an address, nothing (`":5959"`: every interface to listen on, this machine to
  dial), or a name: `net.Dial` tries each of its addresses in order, `net.Listen` takes the first. `net.Listen`
  says a port in use rather than falling back to another address. Since names are looked up with `dns.Lookup`, a
  program that uses sockets has the DNS block too, as Go's `net` does its own lookups. `net.NewSocket`, `Bind` and
  `Connect` stay for event-loop code, multicast and other sockets set up by hand.
- **One socket type, non-blocking underneath.** The same call waits on a plain thread, returns `net.ErrWouldBlock` in
  event-loop code (with `net.NewWatch` saying when to try again; see "EventLoop"), and will suspend a task. The
  alternative, a blocking and a non-blocking type, doubles the API.
- **Sending is whole.** On a plain thread and in a task `net.Send` sends all of it or returns an error; only
  event-loop code gets a part. Short writes are a classic source of bugs.
- **Timeouts per socket**, `net.SetTimeouts(socket, receive, send)`: how long a call waits for progress;
  accepting counts as receiving and connecting as sending. Event-loop code uses timers.
- **Options as typed calls**: broadcast, buffer sizes, no-delay, keepalive (idle,
  interval, count), hop limit, do-not-fragment, multicast (join and leave a group on an interface; interface,
  hop limit and loopback for sending). Typed calls rather than one `SocketSetOption(option, int64)`: a keepalive
  or a group join is not one number, and a `Duration` passed where bytes are meant would compile.
- **No reuse-address option.** TCP sockets always get `SO_REUSEADDR` on unix, which lets a restarted listener bind
  while its old connections finish closing and never lets two listen on one port. Windows gets
  `SO_EXCLUSIVEADDRUSE`: its `SO_REUSEADDR` lets another socket take over a port in use.
- **Errors with names**: `net.ErrAddressInUse`, `net.ErrAddressNotAvailable`, `net.ErrConnectionRefused`,
  `net.ErrConnectionReset`, `net.ErrHostUnreachable`, `net.ErrNetworkUnreachable`, `net.ErrWouldBlock`, `net.ErrMessageTooLong`, and
  the common `errors.Timeout`, `errors.PermissionDenied`, `errors.NotSupported` (no IPv6). A datagram larger than the buffer
  is dropped and reported, never silently cut short.
- **IPv4 and IPv6 in one API**, with dual-stack IPv6 sockets wherever the OS allows; IPv4 peers of an IPv6 socket
  come back as IPv4 addresses, not `::ffff:192.0.2.1`, so `net.AddressEqual` works across both.
- **Addresses are values** of 24 bytes: family, port, the IPv6 scope (an interface index), 16 bytes. Parsing is
  strict (no octal or shortened IPv4, as `inet_aton` takes); names are not looked up, which is DNS's job.
- **A connected UDP socket hears a closed port** (`net.ErrConnectionRefused`); an unconnected one never does, on any OS.
- **Never inherited, never a signal**: sockets are close-on-exec (non-inheritable on Windows), and writing to a
  closed connection is `net.ErrConnectionReset`, never `SIGPIPE`.
- **Not taken**: the "receive into this buffer, then call me" form planned with the event loop (tasks give the
  same readability); a `select`-style call (the loop does that); `SocketShutdown` and the receiving address of a
  datagram (`IP_PKTINFO`), until a program needs them.
- An IPv6 address on an IPv4 socket is a programmer's mistake: `Ensure`.
- Implementation: `socket.c` (addresses), `socket_unix.c`, `socket_windows.c`; under-the-hood.md section 14.

### DNS

Names to addresses (`cframework/network/dns`, package `dns`), through the C library, so `/etc/hosts`, nsswitch
and the OS's own resolver settings apply as users expect.

```c
AddressList found;
error err = dns.Lookup(allocator, NewStringOf("relay.example.com"), &found);   // a plain thread: waits for the answer
at(found, 0).Port = 5959;
AddressListDelete(&found);

NameLookupRef lookup = dns.StartLookup(loop, name, OnFound, session);         // event-loop code
static void OnFound(pointer context, error err, AddressArrayMC addresses) { ... dns.DeleteLookup(&session->lookup); }
```

- **Every address, in the C library's order** (RFC 6724: IPv6 first when this machine can reach IPv6), each once,
  with port 0. An IP address written as text is its own answer, without a lookup. Connecting tries them in turn;
  "happy eyeballs" can come later.
- **A plain thread waits**; `dns.Lookup` on an event loop's thread panics, since the whole loop would wait.
  Event-loop code calls `dns.StartLookup`: the lookup runs on the DNS block's own two threads, started at the
  first lookup, and the answer comes to the code on the loop's thread, never inside the call. A task will wait as a
  plain thread does, suspending only itself. No program passes a pool around for DNS.
- **A lookup can be dropped** at any time with `dns.DeleteLookup`, also inside its own code: the C library cannot be
  interrupted, so the thread finishes and throws the answer away. Lookups go before their loop; an arena the loop
  came from deletes them first by itself.
- **Errors**: `dns.ErrNoSuchHost` (no addresses, or not a name: empty, longer than 253 bytes, a zero byte inside),
  `dns.ErrNoAnswer` (the name servers did not answer or failed), `errors.OutOfMemory`; anything else `errors.System`.
- **Not taken**: an own resolver reading `resolv.conf` (as c-ares), which could cancel lookups and avoid the
  threads, but must follow every platform's resolver settings; other record types (SRV, TXT), until a program
  needs them.
- Implementation: `dns.c` (the queue, the threads, the answer's way back), `dns_unix.c` (`getaddrinfo`),
  `dns_windows.c` (`GetAddrInfoW`); under-the-hood.md section 14.

### Random numbers

From the OS (`cframework/entropy`, package `entropy`). Settled on 2026-10-25.

```c
byte nonce[12];
entropy.Fill(NewArrayOf(byte, nonce));            // for keys and nonces
uint64 id = entropy.Uint64();
Duration jitter = (Duration)entropy.Below(500) * chrono.Millisecond;   // 0 to 499 ms, every value as likely
```

- **Only the OS's source**: `getrandom` on Linux (`/dev/urandom` before 3.17), `arc4random_buf` on macOS and the
  BSDs, `BCryptGenRandom` on Windows. Every value is fit for keys; there is no second, "fast" generator to pick
  by mistake. A seeded generator for tests and simulations can be its own block later.
- **It never fails**: if the OS has no random bytes to give, the process panics. Callers carry no error path that
  could never be tested.
- **At boot it waits** until the kernel's pool is seeded, instead of giving bytes an attacker
  could guess. On a new kernel that is at most a second; an old kernel on a device with few sources of noise
  may take longer.
- **`entropy.Below(limit)`** is unbiased: values that would make some results likelier are drawn again.

### Logging

Lines of text with a level (`cframework/logs`, package `logs`). Settled on 2026-10-25.

```c
LogRef log;
error err = logs.New(allocator, (LogOptions){.Name = NewStringOf("gatewayd"), .Level = logs.Info}, &log);
logs.Write(log, logs.Info, Formatted("connected to {} in {}", FormatAddress(relay), FormatDuration(took)));
// 2026-10-25T13:45:07.123456789Z info gatewayd: connected to 192.0.2.1:5959 in 1.2s
logs.Delete(&log);
```

- **Four levels**, `logs.Error`, `logs.Warning`, `logs.Info`, `logs.Debug`; a line below the log's level costs
  one comparison.
- **The strings block's `{}` formatting**, with typed values: a log line cannot misread its arguments as `printf`
  can.
- **One destination per log**: standard error (the default), a file, syslog on unix, or UDP to a server (one line
  per datagram). A program that wants two makes two logs. No Windows event log: it needs a
  message resource registered for the program; services log to a file.
- **Each line is one write**, from any thread, without a log thread: on files opened for appending and on pipes,
  one write is never mixed with another's. A line is built on the stack, so logging works when memory has run out;
  a line longer than 2 KB is cut, and says so.
- **Under systemd**, when standard error is the journal (`JOURNAL_STREAM`), each line starts with the journal's
  level (`<6>`) and leaves out the time and name, which the journal records itself.
- **Rotation is the system's**: a file is opened for appending, and `logs.Reopen(log)` opens the path again after
  logrotate moved it, by custom when the program gets `SIGHUP`.

### The daemon side

Settled on 2026-10-25.

```c
PidFileRef pidFile;
error err = exec.HoldPidFile(allocator, NewStringOf("/run/gatewayd.pid"), &pidFile);   // errors.AlreadyExists: one is running
...
exec.ReleasePidFile(&pidFile);                    // removes it
```

- **No daemonizing.** Programs stay in the foreground, which systemd, procd, launchd and Windows services expect;
  a plain init script runs them with `start-stop-daemon -b`.
- **The pid file holds a lock** while the program runs (`flock` on unix; a handle shared for reading only on
  Windows), so a second copy is refused with `errors.AlreadyExists`, and a stale file a crash left behind is
  taken over. The lock goes with the process, however it ends.
- **Not now**: dropping privileges, and Windows services, which get their own block later.

### TLS and crypto

Settled on 2026-10-25; not written yet.

- **TLS from mbedTLS**, kept in the repo and built by brick for every target, behind a small `tls` package: a TLS
  stream over a socket, certificates checked unless the program says otherwise. Not written in cframework: TLS is too
  large and too dangerous to write again. OpenSSL was passed over: it is large and uneven on devices.
- **Protocol pieces are cframework's**: ChaCha20-Poly1305, HMAC-SHA1 and HKDF, JSON, websocket, UPnP and
  NAT-PMP, so programs do not each write their own. Decided on 2026-10-28. Each is designed before it
  is written; section 15 lists them.

### Command line

Commands (optional, one level), options and operands:

```
gatewayd  diagnose  --firewall  --server relay.example.com:5959
          └ command └ option     └ option with a value
muxer  -v  T80 T443 U3845:3800
       │   └ operands
       └ option
```

Declared once, in static tables:

```c
string logLevel   = NewStringOf("info");
uint16 mtu        = 1400;
bool   verbose    = false;

Option runOptions[] = {
    NewSettingsFileOption('f', "config", "/etc/gatewayd.conf", "the settings file"),
    NewChoiceOption(0,   "log-level", &logLevel,   "error,info,debug", "how much to log"),
    NewUint16Option(0,   "mtu",       &mtu,        "largest packet offered to peers", 576, 1500),
    NewBoolOption  ('v', "verbose",   &verbose,    "say what happens"),
};

Command commands[] = {
    NewCommand("run",      RunDaemon,       runOptions,      "connect this device to the relay"),
    NewCommand("diagnose", DiagnoseNetwork, diagnoseOptions, "test the network and exit"),
    NewCommand("version",  PrintVersion,    NoOptions,       "print the version and exit"),
};

error Main() {
    return commandline.Run(NewArrayOf(Command, commands), runtime.Allocator(), os.Args());
    // parses, fills the variables, calls the chosen command:
    // error RunDaemon(AllocatorRef allocator, stringArrayMC operands)
}
```

A program without commands has one command whose name is empty:

```c
Command tool[] = { NewCommand("", RunTool, options, "what the tool does") };
return commandline.Run(NewArrayOf(Command, tool), allocator, arguments);
```

- The tables are plain arrays: no allocator, no run-time cost. The `New…Option` macros accept plain literals. A
  target of the wrong type (`&mtu` for a string option) is a compile error.
- `NoOptions` is the table for a command that takes none.
- `commandline.Run` returns the command's own error; `nil` after printing help; or `errors.Usage` after printing what
  was wrong, which exits with status 2.
- String values are views of the command line; nothing is copied.
- Value types: `NewBoolOption`, `NewStringOption`, `NewChoiceOption`, `NewDurationOption` (Go's syntax: `30s`,
  `1m30s`, `250ms`), and `NewInt8Option` … `NewInt64Option`, `NewUint8Option` … `NewUint64Option`, each with a
  minimum and a maximum (for the whole range, pass the type's own, such as `uint16Min, uint16Max`).

Parsing rules, one way to write each thing:

| Kept | Rejected |
|---|---|
| a long name (`--config`) and an optional one-letter alias (`-f`) | grouping: `-vd` |
| the value is the next argument: `--config /etc/x`, `-f /etc/x` | attached values: `-f/etc/x`; `--config=/etc/x` |
| options first, then operands; a bare `--` ends the options; after the first operand, everything is an operand | options after operands |
| a Bool is off unless given | `--no-…`, `--flag false` |
| `-h` / `--help` at every level, generated from the tables | a built-in `--version` (a `version` command does it) |
| usage errors exit with status 2 | |

```
$ gatewayd --help
usage: gatewayd <command> [options]

commands:
  run        connect this device to the relay
  diagnose   test the network and exit
  version    print the version and exit

run "gatewayd <command> --help" to see a command's options

$ gatewayd run --help
usage: gatewayd run [options]

connect this device to the relay

options:
  -f, --config <value>    the settings file (default /etc/gatewayd.conf)
      --mtu <576-1500>    largest packet offered to peers (default 1400)
  -v, --verbose           say what happens
  -h, --help              show this help

$ gatewayd run --mtu 9000
gatewayd run: --mtu: 9000 is outside 576-1500
run "gatewayd run --help" to see the options
```

Every rejected form gets a message that says how to write it instead: `write --config /etc/x`,
`write each option on its own: -v -d`, `write -f /etc/x`.

One table, two sources. A settings file is one more option in the table, `NewSettingsFileOption`: the file is read
first, then the command line, which wins (default < settings file < command line). Settled on 2026-10-25:

```
# /etc/gatewayd.conf: the long option names, one per line
mtu        1400
log-level  debug
verbose    true
```

- **`key value` lines**, `#` comments, as in brick's project files; the keys are the long option names. No JSON:
  a program's settings are flat.
- **Every value gets the command line's own checks**, so a mistake reads `gatewayd.conf:12: mtu: 9000 is outside
  576-1500` and the program exits with status 2. An unknown key, or one set twice, is a mistake too.
- **A boolean** takes `true` or `false`; a key alone means `true`.
- **A missing default file is fine**: the program runs on its defaults. A file named on the command line
  (`--config /etc/x`) must exist.
- No environment variables until something needs them.

## 13. The build system: `brick`

Written in C on cframework, and builds cframework and itself. It lives in the cframework repo, in `brick/`, versioned with
what it builds; until it can build, a temporary script builds and tests (phase 0 in section 14). Named after
cframework's blocks; not `build`, which is a common folder name for output (and excluded by `.gitignore`).

```
brick build                                  # this folder's program, for this machine, Debug
brick build --target linux-mipsle --mode release-safe
brick test --target linux-arm64              # runs under qemu
brick test --all-targets
brick test --compiler clang --standard c23 --sanitize address --fallbacks
brick matrix                                 # the everyday run: modes, fallbacks, sanitizers, must-not-compile
brick matrix wide                            # and gcc and clang in every standard and mode, and every target
brick targets                                # every target, and the toolchain each would use
brick clean
```

The command is always named, as with `go build`: cframework's command line has one way to write each thing.

**What a program is.** Without a project file, the folder brick runs in is one program, named after the folder:
every `.c` file in that folder tree, skipping hidden folders, `output/`, and subfolders that hold a project file
of their own. Files ending in `_test.c` are tests, not part of the program. Platform suffixes (`_linux.c`,
`_unix.c`, `_amd64.c`) choose files for the target, as in cframework's own blocks.

**Which blocks.** The `#include <cframework/…>` lines of the program's files, read as text (no preprocessor run),
say which specs it uses; the same is done for those specs' headers and implementation files, until nothing new is
found. Each spec gets its implementation from `impl/zebra/` unless the project file names another family.

**Where cframework is.** The cframework brick was built from: brick lives in the same repo and records the path when
it is built. A project file can point elsewhere. Versions and fetching come with releases.

**Project file**, `brick.project`, only for choices: one `key value` per line, `#` comments, nothing to learn. An
unknown key is an error that names the allowed ones.

```
program         gatewayd
cframework      ../../codemodify/cframework
implementation  cframework/concurrency/threads  zebra
link            unix  m
```

**What blocks need**, in `brick.block` in the implementation folder, in the same format: `link unix pthread`,
`link windows ws2_32`; and `replaces <spec>` for an implementation that stands in for another spec's (the testing
block's has the test programs' `main` and panics, instead of the runtime's).

**Cache.** One per user (`$XDG_CACHE_HOME/brick`, `~/Library/Caches/brick`, `%LocalAppData%\brick`), shared by
every project, target and mode. Two steps, as in ccache's direct mode and Go's build cache:

- the key is the hash of the toolchain's identity, the target, the mode, the flags and the source's contents;
- it names a manifest: every header the compiler reported reading (`-MD`) with its hash, and the object's hash;
- a hit needs every header to have its hash still; size, time and identity are compared first, so unchanged
  headers are not read again;
- objects are stored under their hash and written atomically, so brick processes running at once share the
  cache safely. A size limit comes later.

Programs land in `output/<target>-<mode>/<program>` in the project.

**Toolchains.** A table of the targets (the phase 0 matrix's: name, OS, CPU, byte order, ARM version, zig triple,
how to run it: natively, under qemu, in brick's Windows VM, or link only). For each target, in order: a toolchain registered in
`~/.config/brick/toolchains` (`linux-mipsle /opt/openwrt/bin/mipsel-openwrt-linux-gcc`), the host's gcc or clang
when the target is this machine, `zig cc -target <triple>`. A toolchain's identity is its path, its `--version`
output and its file's identity.

**Bootstrap.** One command from the repo root, no script, no make:

```
cc -std=c23 -O2 -I. -include brick/bootstrap.h -o brick/brick brick/*.c impl/zebra/*/*.c impl/zebra/*/*/*.c -lpthread
```

`bootstrap.h` picks the platform defines from the compiler's own macros; every cframework implementation file is
compiled, and those for other platforms come out empty, as they check their own define. Then `cd brick && ./brick
build` builds brick the normal way. A single file that includes everything would need every static name in
cframework to be unique across files first: that is the single-file build, a later feature.

**Tests.** The test harness is a cframework block, `cframework/testing`, so applications' tests use it too.
`brick test` runs three kinds:

- **unit tests**: the program's files and every `*_test.c`, linked with the testing block in place of the
  runtime, run once;
- **program tests**: each file in a `program-tests/` folder is a program of its own, on the real runtime, run as
  its `// case:` and `// expect exit|stdout|stderr [(debug|checks on|checks off)]:` lines say, with standard
  output and error told apart;
- **must-not-compile tests**: each file in a `must-not-compile/` folder is compiled with
  `-Dcframework_negative_control`, which must succeed, and without, which must fail.

They run natively, under qemu (through the kernel's binfmt), in brick's Windows VM, or are linked only, as the target says;
with a time limit, so a hang is a failure, not a stuck run. `--fallbacks` forces cframework's fallbacks,
`--sanitize address|thread` adds a sanitizer, `--compiler` and `--standard` pick the compiler and C standard; each
such variant has its own output folder and its own cache keys. `brick matrix` runs the variants the project
should pass, and is what the phase 0 script was. Expectations can be qualified by mode and platform, combined with
commas: `// expect exit (checks on, windows): 3`. `testing.TempDir()` gives a test run a temporary folder of its own,
removed at the end, the same on every OS.

**The Windows VM.** Windows programs run on real Windows: a Windows 11 VM under qemu-system with KVM, installed
once from the user's own ISO by the answer file in `brick/windows-vm/` into `~/.local/share/brick/vms/windows-amd64`.
Every run of one test batch goes into one boot; the system disk is in snapshot mode, so the installed Windows never
changes. Wine was tried first and dropped: it imitates Windows, and a test passing under it proves little.

**Parallel by default**: each compile is a WorkerPool job running the compiler, `threads.ProcessorCount()` at a time;
a file's compiler output is shown whole, never interleaved with another's.

- **Drives existing compilers** (gcc, clang, `zig cc`, vendor SDKs). Targets are named Go-style
  (`linux-mipsle`, `windows-amd64`).
- **Only what is reached is linked**: every function in its own section, and the linker's garbage collection
  (`--gc-sections`, `-dead_strip` on macOS) drops the rest, so a program carries the code it calls, not every
  function of every block it includes. Added on 2026-10-25: the readme's example program went from 47 KB to 41 KB.
- **Built in, later**: the dialect checker, size reports, optional single-file builds (whole-program
  optimisation without link-time optimisation), reproducible output.
- **Order of work**, all done on 2026-10-24: bootstrap and build one program on this machine; the cache; other
  targets through zig; tests; the wide matrix; then the phase 0 script went.

## 14. Order of work

| Phase | Builds | Ends with |
|---|---|---|
| 0 | a temporary script (`zig cc`, qemu, Wine) that builds and tests across the matrix | every later phase verifiable on every target until the build system exists; done, and replaced by brick |
| 1 | foundations: types, runtime (`Main`, `Panic`, errors), allocators (system, arena, debug), arrays, lists, strings and `StringBuilder`, the command line | tests passing on every target |
| 2 | what the build system needs: files and folders, processes, time, content hashing, threads, mutex, condition, channel, worker pool | the same |
| 3 | the build system, on cframework | it replaces the script and builds and tests cframework, and itself, from then on |
| 4 | what network programs need: event loop, tasks, sockets, DNS, random, logging, config; then TLS, crypto, encodings, websocket, port mapping (section 15) | the same |
| 5 | a real daemon on cframework, in its own repo | the daemon running on the matrix |

Each piece is designed before it is written. Work happens on linux-amd64 with gcc first, which is fast and lets
the design settle; other CPUs and compilers are added to the everyday run one at a time. The wider matrix stays
available throughout (`brick matrix wide`).

## 15. What comes next

Still to design and write. The includes are proposals, to settle in each block's design round:

| To do | Proposed include | For |
|---|---|---|
| TLS, from mbedTLS (settled) | `<cframework/network/tls>` | secure connections; websocket runs over it |
| ChaCha20-Poly1305 | `<cframework/crypto/chacha20poly1305>` | sealing and opening packets |
| SHA-1 and HMAC-SHA1 | `<cframework/crypto/hmac>` | signing messages; websocket's handshake needs SHA-1 |
| HKDF | `<cframework/crypto/hkdf>` | keys from a shared secret |
| byte order, base64 | `<cframework/encoding/binary>`, `<cframework/encoding/base64>` | packets on the wire; websocket's handshake |
| JSON | `<cframework/encoding/json>` | web APIs |
| websocket | `<cframework/network/websocket>` | connections through web proxies and firewalls, over TLS |
| UPnP and NAT-PMP | `<cframework/network/portmapping>` | opening a port on the home router |

Questions for those rounds: whether the crypto is cframework's own code or the same code mbedTLS brings for TLS
anyway; JSON as a stream of tokens, a tree, or both; websocket as client only, or server too; UPnP needs SSDP
(UDP multicast), a small HTTP client and a little XML, which may become blocks of their own.

## 16. Filled in while writing; to review

All items reviewed and settled on 2026-10-23.

## 17. Open

- **MSVC**: not supported for now; possible later. As of October 2026, Microsoft's `cl.exe` has C11 and C17
  (except atomics, still experimental since 2022) and parts of C23, but none of the GCC/clang attributes cframework
  uses (must-use, non-null, cleanup), no `__atomic` builtins, and only AddressSanitizer. If MSVC-compatible builds
  are ever needed, `clang-cl` (shipped with Visual Studio) gives them with the same code paths as clang.

## 18. How it will be verified

Everyday: `brick matrix` in `tests/` builds and runs on linux-amd64 with gcc (C23, Debug and
ReleaseFast): the unit tests, the same tests with every fallback forced, under AddressSanitizer with
UndefinedBehaviorSanitizer and under ThreadSanitizer, the program tests (checked from outside: exit status,
standard output and standard error apart), and the must-not-compile tests. Other CPUs and compilers join it one at
a time.

Available on this development machine with `brick matrix wide`:

- **Built and run:** Linux on 386, amd64, arm, arm64, mips, mipsle, mips64, ppc, ppc64le, riscv64, s390x
  (big-endian) and loong64, through zig and qemu-user; Windows 386 and amd64 in brick's Windows 11 VM under
  qemu-system with KVM.
- **Built and linked only:** Windows arm64, macOS amd64 and arm64, FreeBSD.
- **Last wide run (2026-10-24, with sockets):** 98 results in eight minutes: 86 pass (gcc and clang in every
  standard and mode, fallbacks, sanitizers, must-not-compile, programs, 13 Linux targets, Windows amd64 and 386 on
  real Windows 11), 10 linked only, and ARMv5, which zig could not link atomics for; since cframework supplies ARMv5's
  atomic helpers itself, its whole suite passes there too.
- **Host:** gcc and clang under C23 and C2y (the next standard), with the sanitizers.
- **Not covered here:** MSVC, real devices, Android and iOS at runtime, the old vendor GCCs.
