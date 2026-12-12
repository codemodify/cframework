# ![](https://fonts.gstatic.com/s/i/materialiconsoutlined/flare/v4/24px.svg) cframework

A small set of building blocks for writing C that reads well and runs fast, from desktops down to small IoT devices.

- **A readable subset of C.** A short vocabulary (`int32`, `usize`, `string`, `byteArray`, `error`, `nil`) replaces
  the hard parts of C: platform-sized integers, `const` placement, pointer declarators, function-pointer syntax.
- **C speed, Go syntax and style, Rust-like safety where C allows it, Zig ideas.** Arrays and strings carry their
  length and are checked; allocators are passed explicitly and hand out zeroed memory; errors are values; checks
  stay on in release builds that ship.
- **Compiled in, not linked.** A program uses the blocks it needs, and nothing else ends up in it.
- **One way to do each thing.** Nothing is kept for compatibility; anything that carries history rather than value
  is rejected.

New here? [samples/tour/main.c](samples/tour/main.c) shows the main ideas in one short file, from numbers to channels.

## A program

```c
#include <cframework/commandline>
#include <cframework/os>
#include <cframework/runtime>
#include <cframework/strings>

static string name;
static uint8 times;

static error Greet(AllocatorRef allocator, stringArrayMC operands) {
	(void)allocator, (void)operands;
	for (uint8 i = 0; i < times; i++) {
		os.WriteStdout(strings.Format("hello, {}\n", FormatString(name)));
	}
	return nil;
}

error Main() {
	name = NewStringOf("world");
	times = 1;
	Option options[] = {
		NewStringOption('n', "name", &name, "who to greet"),
		NewUint8Option('t', "times", &times, "how many times", 1, 10),
	};
	Command greet[] = {NewCommand("", Greet, options, "greets someone")};
	return commandline.Run(NewArrayOf(Command, greet), runtime.Allocator(), os.Args());
}
```

```
$ greet --times 2 --name cframework
hello, cframework
hello, cframework

$ greet --times 20
greet: --times: 20 is outside 1-10
run "greet --help" to see the options
```

cframework provides `main`; the program writes `Main()`, and asks `runtime.Allocator()` and `os.Args()` for
what C's `main` is handed. A returned error ends the program with exit status 1, a wrong command line with 2. In
Debug builds the allocator is a memory check that reports every block never freed.

## Blocks

A program includes specs: one header each in `cframework/`, reached through a symlink without the `.h`. Each
spec's implementation is the folder at the same path in `impl/zebra/`, one file per platform where platforms
differ; another family of implementations can go beside zebra.

```
cframework/concurrency/threads.h        the spec
cframework/concurrency/threads          a link to it, for #include <cframework/concurrency/threads>
impl/zebra/concurrency/threads/         thread_unix.c, thread_windows.c, brick.block
```

| Include | What it holds | |
|---|---|---|
| `<cframework/types>` | the vocabulary: numbers, `Duration`, references, array and list types, strings, errors, `Ensure`, `Deferred`; the built-ins `len`, `at` and `part` | ready |
| `<cframework/runtime>` | `Main`, panics, the common errors | ready |
| `<cframework/memory>` | allocators (system, arena, the memory check); values; `DefineArray` and the array and list functions it writes per type; the built-in `append` | ready |
| `<cframework/strings>` | `StringBuilder`, `{}` formatting, C strings | ready |
| `<cframework/strconv>` | numbers and booleans from text | ready |
| `<cframework/commandline>` | commands and options declared in tables; parsing, help and settings files from the tables | ready |
| `<cframework/chrono>` | the monotonic clock and the wall clock, kept apart by type; sleeping; RFC 3339 times; durations from text | ready |
| `<cframework/concurrency/threads>` | threads, started at once and always waited for | ready |
| `<cframework/concurrency/locks>` | `Mutex`, `Guarded` (data reachable only under its lock), `Condition`, `Once` | ready |
| `<cframework/concurrency/atomic>` | atomic counters, flags and pointers | ready |
| `<cframework/concurrency/channels>` | Go-style channels between threads; a send hands the message over | ready |
| `<cframework/os>` | whole files read and replaced atomically, open files, folders, file information; the command line and the environment | ready |
| `<cframework/path/filepath>` | paths as text: base, folder, extension, joining | ready |
| `<cframework/exec>` | running programs: captured output, time limits, PATH lookup, nothing left behind; a locked pid file | ready |
| `<cframework/hash/blake3>` | BLAKE3 content hashing, for the build cache | ready |
| `<cframework/concurrency/workers>` | threads for blocking work; finished jobs come back on a channel | ready |
| `<cframework/testing>` | unit tests: `Test`, `Check`, `CheckPanics`, `testing.TempDir` | ready |
| `<cframework/concurrency/eventloop>` | one loop per thread: socket watches, timers, channel watches, signals; epoll, kqueue, poll, Windows' AFD | ready |
| `<cframework/concurrency/tasks>` | Go-style tasks on an event loop: code that reads top to bottom, and a waiting call lets the loop's other tasks run | ready |
| `<cframework/network/net>` | UDP and TCP over IPv4 and IPv6 (dual-stack), addresses as values, network interfaces; on threads, on event loops and in tasks | ready |
| `<cframework/network/dns>` | names to addresses through the C library: a plain thread waits, an event loop gets the answer later | ready |
| `<cframework/entropy>` | random numbers from the OS, fit for keys; nothing to check, nothing to seed | ready |
| `<cframework/logs>` | lines with a level to standard error (the journal's form under systemd), a file, syslog or a UDP server | ready |
| [`brick`](brick/) | the build system: finds a program's blocks from its includes, compiles in parallel through a content-addressed cache, cross-compiles through zig, tests natively, under qemu and in a Windows VM | ready |
| TLS, crypto, JSON, websocket | [design.md](design.md) section 15 lists them | next |

## Building and testing

brick, cframework's build system, builds itself after one bootstrap command, then builds any program on cframework:

```
cc -std=c23 -O2 -I. -include brick/bootstrap.h -o brick/brick brick/*.c impl/zebra/*/*.c impl/zebra/*/*/*.c -lpthread
cd brick && ./brick build                    # brick, by brick: output/linux-amd64-debug/brick
brick build --target linux-arm64 --mode release-fast
brick targets
```

cframework's own tests, from `tests/`:

```
brick test                                   # this machine, Debug: unit tests, program tests, must-not-compile
brick matrix                                 # Debug and ReleaseFast, forced fallbacks, both sanitizers: 10 seconds
brick matrix wide                            # gcc and clang in C23 and C2y, every mode, every target through zig;
                                             # Windows in brick's Windows VM (brick/windows-vm/)
```

New to cframework? [tutorial/](tutorial/) teaches it to a C programmer in ten small steps. Then, one small program
per feature, in [samples/](samples/): errors, text, time, memory, files, processes, sockets, DNS, threads, locks,
channels, event loops, tasks and more. In a sample's folder:

```
brick build && output/linux-amd64-debug/sockets
```

Work happens on linux-amd64 with gcc first; other CPUs and compilers join the everyday run one at a time. cframework
is written in C23 (GCC 15 or clang 19 at least; zig's compiler builds every cross target).

## Read more

- [design.md](design.md): what cframework offers, its rules, and why.
- [under-the-hood.md](under-the-hood.md): every platform and compiler detail cframework hides, how, and why.

## License

[The Free License](license).
