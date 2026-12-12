#ifndef brick_h
#define brick_h

//
// brick: cframework's build system, written on cframework. design.md section 13.
//
// The pieces: targets.c (the targets and their toolchains), project.c (brick.project and brick.block files),
// program.c (which files make a program, and which blocks they use), build.c (a build's settings and flags),
// cache.c (what was compiled before), compile.c (compiling and linking), test.c (running tests and the matrix),
// main.c (the commands).
//
// Work on the main thread allocates from the build's arena and gives nothing back: the arena goes at the end.
// Compile jobs run on pool threads, so they allocate from the shared allocator and give back what they take.
//

#include <cframework/chrono>
#include <cframework/commandline>
#include <cframework/concurrency/threads>
#include <cframework/concurrency/workers>
#include <cframework/exec>
#include <cframework/hash/blake3>
#include <cframework/memory>
#include <cframework/os>
#include <cframework/path/filepath>
#include <cframework/runtime>
#include <cframework/strconv>
#include <cframework/strings>
#include <cframework/types>

DeclareError(errBuildFailed);     // a compile or the link failed; the compiler has said why
DeclareError(errTestsFailed);     // a test failed; it has said which
DeclareError(errNoToolchain);     // nothing on this machine compiles for the target
DeclareError(errProjectInvalid);  // a project or block file says something brick does not understand
DeclareError(errNoCframework);    // cframework is not where it was looked for

// ~~~~ text

// the first word of `rest`, which then holds what follows it
string NextWord(stringRef rest);

// "a/b", from the allocator (the build's arena)

// a copy, from the allocator
string TextCopy(AllocatorRef allocator, string text);

void Say(string text);		 // to standard output
void Complain(string text);	 // to standard error

// ~~~~ targets and toolchains

typedef struct {
	string Name;          // "linux-mipsle"
	string Zig;           // zig's name for it: "mipsel-linux-musleabi"
	stringArrayMC Flags;  // what zig needs besides: "-mcpu=cortex_a7"
	string Os;            // "linux", as in the cframework_os_ define
	string Arch;          // "mipsle"
	string Endian;        // "little" or "big"
	int32 Arm;            // the ARM version, or 0
	string Runner;        // "native", "qemu", "windows-vm" (brick's Windows VM) or "link"
} Target;
DefineRef(Target);
DefineArray(Target);

TargetArrayMC Targets(void);
TargetRefMC FindTarget(string name);  // nil: no such target
TargetRefMC HostTarget(void);		  // the one brick itself was built for
bool TargetIsUnix(TargetRefMC target);

// whether a source file is for the target, by its last `_suffix`: none, the OS, `unix`, or the CPU
bool FileIsForTarget(string path, TargetRefMC target);

typedef struct {
	stringList Command;		// the compiler, and what comes before its own arguments: {"zig", "cc", "-target", ...}
	string Kind;			// "gcc" or "clang", as in the cframework_compiler_ define
	string Description;		// for `brick targets`
	Hash Identity;			// the compiler's path, its version text and its file
} Toolchain;
DefineRef(Toolchain);

// `compiler`, when given; a registered toolchain; the host's own compiler for the host; or zig (first, with `zig`)
[[nodiscard]] error FindToolchain(AllocatorRef allocator, TargetRefMC target, string compiler, bool zig, ToolchainRef toolchain);

// ~~~~ project and block files: one `key value` per line

typedef struct {
	string Key;
	string Value;
	usize Line;
} Setting;
DefineArray(Setting);

// the file's settings; a missing file gives none. Keys not in `allowed` ("program cframework link") are errors.
[[nodiscard]] error ReadSettings(AllocatorRef allocator, string path, string allowed, SettingListRef settings);

// ~~~~ a build

typedef enum { BuildModeDebug, BuildModeReleaseSafe, BuildModeReleaseFast, BuildModeReleaseSmall } BuildMode;

string BuildModeName(BuildMode mode);  // "release-safe"
BuildMode BuildModeOf(string name);

// what a build is asked for: the command line's options
typedef struct {
	string Target;		// "": this machine
	BuildMode Mode;
	string Compiler;	// "": the target's usual toolchain
	string Standard;	// "": C23
	string Sanitizer;	// "", "address" (with undefined behaviour) or "thread"
	bool Fallbacks;		// every fallback forced: cframework_test_fallbacks
	bool Zig;			// zig even for this machine, as the matrix's cross builds do
	bool Verbose;
	bool Quiet;			// no summary line per program
} BuildOptions;

typedef struct {
	AllocatorRef shared;	// thread-safe: what compile jobs allocate from
	AllocatorRef memory;	// the build's arena, for what lives as long as the build; the main thread's
	BuildOptions options;
	string project;			// the project's folder
	string cframework;		// cframework's folder
	string program;			// the program's name
	SettingList settings;	// the project file's
	TargetRefMC target;
	BuildMode mode;
	Toolchain toolchain;
	stringList flags;		// the compiler's arguments every file shares
	stringList linkFlags;	// what the link needs besides objects and libraries: sanitizers
	stringList sources;		// what is compiled
	stringList libraries;	// what is linked: "-lpthread"
	string cache;			// the cache's folder
	string output;			// output/<target>-<mode>[-...]: where programs land
	string variant;			// "linux-amd64 gcc c23 debug", for test reports
	bool verbose;
} Build;
DefineRef(Build);

// everything a build needs before it compiles, for the project in the current folder
[[nodiscard]] error PrepareBuild(AllocatorRef shared, AllocatorRef memory, BuildOptions options, BuildRef build);

// the project's files, by what they are for
typedef struct {
	stringList program;		   // the program's own `.c` files
	stringList unitTests;	   // `*_test.c`
	stringList programTests;   // in `program-tests/` folders: each a program of its own
	stringList negativeTests;  // in `must-not-compile/` folders
	stringList headers;		   // the project's `.h` files, which name blocks too
} ProjectFiles;
DefineRef(ProjectFiles);

[[nodiscard]] error FindProjectFiles(BuildRefMC build, ProjectFilesRef found);

// compiles these files, with the blocks they use: fills `sources` and `libraries`
[[nodiscard]] error UseFiles(BuildRef build, stringList found, stringList headers);

// the cache's folder, made if missing
[[nodiscard]] error CacheFolder(AllocatorRef allocator, stringRef folder);

// compiles what is not in the cache, in parallel, then links `program` into `output`
[[nodiscard]] error CompileAndLink(BuildRef build);

// where a program lands: `output/<program>`, with ".exe" for Windows
string ProgramPath(BuildRefMC build, string program);

// ~~~~ tests

typedef struct {
	bool Unit;		  // the unit tests
	bool Programs;	  // the program tests
	bool Negative;	  // the must-not-compile tests
} TestParts;

typedef struct {
	string Label;	  // "linux-amd64 gcc c23 debug programs"
	string Outcome;	  // "pass", "fail", "error" (it did not build), "built" (nothing here can run it)
	string Detail;
} TestResult;
DefineArray(TestResult);

// builds and runs the project's tests for one build; adds a result for each part
[[nodiscard]] error RunTests(BuildRef build, TestParts parts, TestResultListRef results);

// one run of a test program
typedef struct {
	string Name;		  // the program's name
	string Binary;		  // where brick put it
	stringList Arguments;
	Duration Limit;		  // stopped after this long
	bool Ran;			  // false: nothing here can run programs for the target
	bool TimedOut;
	int32 ExitCode;
	string Output;		  // standard output
	string ErrorOutput;	  // standard error
	error Err;			  // it could not be started
} TestRun;
DefineRef(TestRun);
DefineArray(TestRun);

// runs them on the target: natively or under qemu one by one, in brick's Windows VM all in one boot
[[nodiscard]] error RunOnTarget(BuildRefMC build, TestRunList runs);

// in brick's Windows VM (vm.c); a VM that is not set up leaves every run not run
[[nodiscard]] error RunInWindowsVm(BuildRefMC build, TestRunList runs);

// the results as a table; true when all of them passed
bool ReportResults(AllocatorRef memory, TestResultList results);

// ~~~~ the cache, for one source file

typedef struct {
	Hash key;
	string Object;	// the object's path in the cache, once found or stored; in `objectText`
	char objectText[4096];
} CacheEntry;
DefineRef(CacheEntry);

// the key for compiling `source` with this build's toolchain and flags
[[nodiscard]] error CacheKey(BuildRefMC build, string source, CacheEntryRef entry);

// true when the cache holds an object for the key whose headers are all unchanged; sets entry->Object
bool CacheFind(BuildRefMC build, CacheEntryRef entry);

// keeps a freshly compiled object and the headers it read (from the compiler's dependency file)
[[nodiscard]] error CacheStore(BuildRefMC build, CacheEntryRef entry, string object, string dependencies, string source);

#endif
