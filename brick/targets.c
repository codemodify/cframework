#include "brick.h"

// The targets brick knows, as the phase 0 script had them. A target is named Go-style, after its OS and CPU; the
// zig name picks zig's C library and CPU for it.

#define text(literal) NewStringOf(literal)
#define flags(...) {(string[]){__VA_ARGS__}, sizeof((string[]){__VA_ARGS__}) / sizeof(string)}
#define noFlags {nil, 0}

static Target const targets[] = {
	{text("linux-amd64"), text("x86_64-linux-musl"), noFlags, text("linux"), text("amd64"), text("little"), 0, text("native")},
	{text("linux-amd64-glibc"), text("x86_64-linux-gnu"), noFlags, text("linux"), text("amd64"), text("little"), 0, text("native")},
	{text("linux-386"), text("x86-linux-musl"), noFlags, text("linux"), text("386"), text("little"), 0, text("native")},
	{text("linux-arm64"), text("aarch64-linux-musl"), noFlags, text("linux"), text("arm64"), text("little"), 0, text("qemu")},
	{text("linux-armv7"), text("arm-linux-musleabihf"), flags(text("-mcpu=cortex_a7")), text("linux"), text("arm"), text("little"), 7, text("qemu")},
	{text("linux-armv5"), text("arm-linux-musleabi"), flags(text("-mcpu=arm926ej_s")), text("linux"), text("arm"), text("little"), 5, text("qemu")},
	{text("linux-mips"), text("mips-linux-musleabi"), noFlags, text("linux"), text("mips"), text("big"), 0, text("qemu")},
	{text("linux-mipsle"), text("mipsel-linux-musleabi"), noFlags, text("linux"), text("mipsle"), text("little"), 0, text("qemu")},
	{text("linux-mips64"), text("mips64-linux-muslabi64"), flags(text("-Wno-option-ignored")), text("linux"), text("mips64"), text("big"), 0, text("qemu")},
	{text("linux-ppc"), text("powerpc-linux-musleabi"), noFlags, text("linux"), text("ppc"), text("big"), 0, text("qemu")},
	{text("linux-ppc64le"), text("powerpc64le-linux-musl"), noFlags, text("linux"), text("ppc64le"), text("little"), 0, text("qemu")},
	{text("linux-riscv64"), text("riscv64-linux-musl"), noFlags, text("linux"), text("riscv64"), text("little"), 0, text("qemu")},
	{text("linux-s390x"), text("s390x-linux-musl"), noFlags, text("linux"), text("s390x"), text("big"), 0, text("qemu")},
	{text("linux-loong64"), text("loongarch64-linux-musl"), noFlags, text("linux"), text("loong64"), text("little"), 0, text("qemu")},
	{text("windows-amd64"), text("x86_64-windows-gnu"), noFlags, text("windows"), text("amd64"), text("little"), 0, text("windows-vm")},
	{text("windows-386"), text("x86-windows-gnu"), noFlags, text("windows"), text("386"), text("little"), 0, text("windows-vm")},
	{text("windows-arm64"), text("aarch64-windows-gnu"), noFlags, text("windows"), text("arm64"), text("little"), 0, text("link")},
	{text("darwin-amd64"), text("x86_64-macos"), noFlags, text("darwin"), text("amd64"), text("little"), 0, text("link")},
	{text("darwin-arm64"), text("aarch64-macos"), noFlags, text("darwin"), text("arm64"), text("little"), 0, text("link")},
	{text("freebsd-amd64"), text("x86_64-freebsd"), noFlags, text("freebsd"), text("amd64"), text("little"), 0, text("link")},
	{text("freebsd-arm64"), text("aarch64-freebsd"), noFlags, text("freebsd"), text("arm64"), text("little"), 0, text("link")},
};

static char const* const unixSystems[] = {"linux", "darwin", "freebsd", "netbsd", "openbsd", "dragonfly", "solaris",
										  "illumos", "aix", "hurd", "android", "ios"};
static char const* const otherSystems[] = {"windows"};
static char const* const architectures[] = {"386", "amd64", "arm", "arm64", "mips", "mipsle", "mips64", "mips64le",
											"ppc", "ppc64", "ppc64le", "riscv64", "s390x", "loong64"};

static bool isOneOf(string word, char const* const* list, usize count) {
	for (usize i = 0; i < count; i++) {
		if (strings.Equal(word, (string){list[i], strlen(list[i])})) {
			return true;
		}
	}
	return false;
}

#define listCount(list) (sizeof(list) / sizeof((list)[0]))

TargetArrayMC Targets(void) { return (TargetArrayMC){targets, listCount(targets)}; }

TargetRefMC FindTarget(string name) {
	for (usize i = 0; i < listCount(targets); i++) {
		if (strings.Equal(targets[i].Name, name)) {
			return &targets[i];
		}
	}
	return nil;
}

// what brick was built for, from the defines it was built with
#if defined(cframework_os_linux)
#define hostOs "linux"
#elif defined(cframework_os_darwin)
#define hostOs "darwin"
#elif defined(cframework_os_freebsd)
#define hostOs "freebsd"
#elif defined(cframework_os_windows)
#define hostOs "windows"
#else
#define hostOs "unknown"
#endif

#if defined(cframework_arch_amd64)
#define hostArch "amd64"
#elif defined(cframework_arch_386)
#define hostArch "386"
#elif defined(cframework_arch_arm64)
#define hostArch "arm64"
#elif defined(cframework_arch_arm)
#define hostArch "arm"
#elif defined(cframework_arch_mips)
#define hostArch "mips"
#elif defined(cframework_arch_mipsle)
#define hostArch "mipsle"
#elif defined(cframework_arch_mips64)
#define hostArch "mips64"
#elif defined(cframework_arch_ppc)
#define hostArch "ppc"
#elif defined(cframework_arch_ppc64le)
#define hostArch "ppc64le"
#elif defined(cframework_arch_riscv64)
#define hostArch "riscv64"
#elif defined(cframework_arch_s390x)
#define hostArch "s390x"
#elif defined(cframework_arch_loong64)
#define hostArch "loong64"
#else
#define hostArch "unknown"
#endif

static bool isHost(TargetRefMC target) {
	return strings.Equal(target->Os, NewStringOf(hostOs)) && strings.Equal(target->Arch, NewStringOf(hostArch));
}

TargetRefMC HostTarget(void) {
	for (usize i = 0; i < listCount(targets); i++) {
		if (isHost(&targets[i])) {
			return &targets[i];
		}
	}
	return nil;
}

bool TargetIsUnix(TargetRefMC target) { return isOneOf(target->Os, unixSystems, listCount(unixSystems)); }

bool FileIsForTarget(string path, TargetRefMC target) {
	string name = filepath.Base(path);
	usize dot = name.Length;
	while (dot > 0 && name.Data[dot - 1] != '.') {
		dot--;
	}
	string stem = dot > 0 ? part(name, 0, dot - 1) : name;
	usize underscore = stem.Length;
	while (underscore > 0 && stem.Data[underscore - 1] != '_') {
		underscore--;
	}
	if (underscore == 0) {
		return true;  // no suffix: for every target
	}
	string suffix = part(stem, underscore, stem.Length);
	bool platform = isOneOf(suffix, unixSystems, listCount(unixSystems)) || isOneOf(suffix, otherSystems, listCount(otherSystems)) ||
					isOneOf(suffix, architectures, listCount(architectures)) || strings.Equal(suffix, NewStringOf("unix"));
	if (!platform) {
		return true;  // a suffix that names no platform: `process_test`, `list_impl`
	}
	return strings.Equal(suffix, target->Os) || strings.Equal(suffix, target->Arch) ||
		   (strings.Equal(suffix, NewStringOf("unix")) && TargetIsUnix(target));
}

// ~~~~ toolchains

// the compiler's identity: its path, what it says of its version, and its file
static error identify(AllocatorRef allocator, ToolchainRef toolchain) {
	stringList command = stringListNew(allocator, (ListOptions){});
	for (usize i = 0; i < toolchain->Command.Length; i++) {
		if (append(&command, toolchain->Command.Data[i]) != nil) {
			return errors.OutOfMemory;
		}
	}
	if (append(&command, NewStringOf("--version")) != nil) {
		return errors.OutOfMemory;
	}
	ProcessResult result;
	error err = exec.Run(allocator, (ProcessOptions){.Arguments = {command.Data, command.Length}, .Output = exec.OutputCapture}, &result);
	if (err != nil) {
		return err;
	}
	if (result.ExitCode != 0) {
		strings.Delete(allocator, &result.Output);
		return errNoToolchain;
	}
	Hasher hasher = blake3.NewHasher();
	for (usize i = 0; i < toolchain->Command.Length; i++) {
		blake3.AddString(&hasher, toolchain->Command.Data[i]);
		blake3.AddString(&hasher, NewStringOf("\n"));
	}
	blake3.AddString(&hasher, result.Output);
	FileInfo info;
	if (os.Stat(toolchain->Command.Data[0], &info) == nil) {
		uint64 facts[] = {info.Size, (uint64)info.Modified.nanoseconds, info.Identity.Volume, info.Identity.Number};
		blake3.Add(&hasher, (byteArrayMC){(byte const*)facts, sizeof(facts)});
	}
	toolchain->Identity = blake3.Finish(&hasher);
	toolchain->Kind = strings.Contains(result.Output, NewStringOf("clang")) ? NewStringOf("clang") : NewStringOf("gcc");
	strings.Delete(allocator, &result.Output);
	return nil;
}

static error commandOf(AllocatorRef allocator, ToolchainRef toolchain, string program) {
	string path;
	error err = exec.LookPath(allocator, program, &path);
	if (err != nil) {
		return err;
	}
	toolchain->Command = stringListNew(allocator, (ListOptions){});
	return append(&toolchain->Command, path);
}

// one line per toolchain: "<target> <compiler> [arguments...]"
static error registered(AllocatorRef allocator, TargetRefMC target, ToolchainRef toolchain, bool* found) {
	*found = false;
	string folder;
	string home;
	if (os.LookupEnv(NewStringOf("XDG_CONFIG_HOME"), &folder) && folder.Length > 0) {
		folder = filepath.Join(allocator, folder, NewStringOf("brick"));
	} else if (os.LookupEnv(NewStringOf("HOME"), &home)) {
		folder = filepath.Join(allocator, home, NewStringOf(".config/brick"));
	} else {
		return nil;
	}
	byteArray contents;
	error err = os.ReadFile(allocator, filepath.Join(allocator, folder, NewStringOf("toolchains")), &contents);
	if (err == errors.NotFound) {
		return nil;
	}
	if (err != nil) {
		return err;
	}
	string rest = StringOfBytes(contents);
	string line;
	for (bool more = true; more;) {
		more = strings.Cut(rest, '\n', &line, &rest);
		line = strings.TrimSpace(line);
		if (line.Length == 0 || line.Data[0] == '#') {
			continue;
		}
		string words = line;
		if (!strings.Equal(NextWord(&words), target->Name)) {
			continue;
		}
		toolchain->Command = stringListNew(allocator, (ListOptions){});
		while (words.Length > 0) {
			if (append(&toolchain->Command, NextWord(&words)) != nil) {
				return errors.OutOfMemory;
			}
		}
		if (toolchain->Command.Length == 0) {
			continue;
		}
		*found = true;
		toolchain->Description = TextCopy(allocator, line);
		return nil;	 // the contents stay with the allocator: the command's words point into them
	}
	byteArrayDelete(allocator, &contents);
	return nil;
}

error FindToolchain(AllocatorRef allocator, TargetRefMC target, string compiler, bool zig, ToolchainRef toolchain) {
	Ensure(target != nil);
	*toolchain = (Toolchain){};
	if (compiler.Length > 0) {	// asked for by name: used as it is, for whatever target
		error err = commandOf(allocator, toolchain, compiler);
		if (err != nil) {
			return err == errors.NotFound ? errNoToolchain : err;
		}
		toolchain->Description = toolchain->Command.Data[0];
		return identify(allocator, toolchain);
	}
	bool found = false;
	error err = zig ? nil : registered(allocator, target, toolchain, &found);
	if (err != nil) {
		return err;
	}
	if (!found && !zig && isHost(target)) {
		char const* compilers[] = {"gcc", "clang", "cc"};
		for (usize i = 0; i < listCount(compilers) && !found; i++) {
			found = commandOf(allocator, toolchain, (string){compilers[i], strlen(compilers[i])}) == nil;
		}
		if (found) {
			toolchain->Description = toolchain->Command.Data[0];
		}
	}
	if (!found && commandOf(allocator, toolchain, NewStringOf("zig")) == nil) {
		error appended = append(&toolchain->Command, NewStringOf("cc"));
		if (appended == nil) {
			appended = append(&toolchain->Command, NewStringOf("-target"));
		}
		if (appended == nil) {
			appended = append(&toolchain->Command, target->Zig);
		}
		for (usize i = 0; appended == nil && i < target->Flags.Length; i++) {
			appended = append(&toolchain->Command, target->Flags.Data[i]);
		}
		if (appended != nil) {
			return appended;
		}
		StringBuilder description = strings.NewBuilder(allocator, (StringBuilderOptions){});
		strings.AppendFormat(&description, "zig cc -target {}", FormatString(target->Zig));
		toolchain->Description = strings.Text(&description);
		found = true;
	}
	if (!found) {
		return errNoToolchain;
	}
	return identify(allocator, toolchain);
}
