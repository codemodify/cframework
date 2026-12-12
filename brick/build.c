#include "brick.h"

// A build's settings: the project, where cframework is, the target and its toolchain, and the flags every file is
// compiled with. A build's variant (compiler, standard, fallbacks, sanitizer) gets its own output folder, and its
// flags make its own cache keys.

DefineError(errNoCframework, "cframework was not found");

string BuildModeName(BuildMode mode) {
	switch (mode) {
	case BuildModeReleaseSafe:
		return NewStringOf("release-safe");
	case BuildModeReleaseFast:
		return NewStringOf("release-fast");
	case BuildModeReleaseSmall:
		return NewStringOf("release-small");
	case BuildModeDebug:
		break;
	}
	return NewStringOf("debug");
}

BuildMode BuildModeOf(string name) {
	for (BuildMode mode = BuildModeDebug; mode <= BuildModeReleaseSmall; mode++) {
		if (strings.Equal(BuildModeName(mode), name)) {
			return mode;
		}
	}
	return BuildModeDebug;
}

static string setting(BuildRefMC build, char const* key) {
	for (usize i = 0; i < build->settings.Length; i++) {
		if (strings.Equal(build->settings.Data[i].Key, (string){key, strlen(key)})) {
			return build->settings.Data[i].Value;
		}
	}
	return (string){nil, 0};
}

static bool isCframework(AllocatorRef memory, string folder) {
	FileInfo info;
	return os.Stat(filepath.Join(memory, folder, NewStringOf("cframework/types")), &info) == nil;
}

// the project's choice; the cframework brick was built from; or the nearest folder above that holds one
static error findCframework(BuildRef build) {
	string chosen = setting(build, "cframework");
	if (chosen.Length > 0) {
		build->cframework = filepath.IsAbs(chosen) ? chosen : filepath.Join(build->memory, build->project, chosen);
		return isCframework(build->memory, build->cframework) ? nil : errNoCframework;
	}
#if defined(cframework_root)
	if (isCframework(build->memory, NewStringOf(cframework_root))) {
		build->cframework = NewStringOf(cframework_root);
		return nil;
	}
#endif
	for (string folder = build->project;; folder = filepath.Dir(folder)) {
		if (isCframework(build->memory, folder)) {
			build->cframework = folder;
			return nil;
		}
		if (folder.Length <= 1) {
			return errNoCframework;
		}
	}
}

static error add(stringListRef list, char const* flag) { return append(list, (string){flag, strlen(flag)}); }

static error addJoined(BuildRef build, stringListRef list, char const* prefix, string value) {
	StringBuilder flag = strings.NewBuilder(build->memory, (StringBuilderOptions){});
	strings.AppendFormat(&flag, "{}{}", FormatString((string){prefix, strlen(prefix)}), FormatString(value));
	return append(list, strings.Text(&flag));
}

// what every file is compiled with: the language, warnings as errors, the mode, the platform defines
static error setFlags(BuildRef build) {
	BuildOptions options = build->options;
	stringListRef flags = &build->flags;
	*flags = stringListNew(build->memory, (ListOptions){});
	build->linkFlags = stringListNew(build->memory, (ListOptions){});
	error err = addJoined(build, flags, "-std=", options.Standard.Length > 0 ? options.Standard : NewStringOf("c23"));
	char const* warnings[] = {"-Wall", "-Wextra", "-Werror", "-Wstrict-prototypes", "-Wvla"};
	for (usize i = 0; err == nil && i < sizeof(warnings) / sizeof(warnings[0]); i++) {
		err = add(flags, warnings[i]);
	}
	if (options.Sanitizer.Length > 0) {
		// the sanitizers want some optimisation and the debug information for their reports
		bool address = strings.Equal(options.Sanitizer, NewStringOf("address"));
		char const* sanitize = address ? "-fsanitize=address,undefined" : "-fsanitize=thread";
		char const* compile[] = {"-O1", "-g", sanitize, "-fno-sanitize-recover=all"};
		for (usize i = 0; err == nil && i < 4; i++) {
			err = add(flags, compile[i]);
		}
		if (err == nil && !address) {
			err = add(flags, "-Dcframework_test_without_panics");	// see CheckPanics in the testing block
		}
		err = err != nil ? err : add(&build->linkFlags, sanitize);
	} else if (build->mode == BuildModeDebug) {
		err = err != nil ? err : add(flags, "-O0");
		err = err != nil ? err : add(flags, "-g");
		if (err == nil && strings.Equal(build->toolchain.Kind, NewStringOf("gcc"))) {
			// at -O0 GCC keeps every unused static variable, so each package table, and the inline functions a table
			// names (the atomics), would be compiled into every object file; clang drops them by itself
			err = add(flags, "-ftoplevel-reorder");
		}
	} else {
		err = err != nil ? err : add(flags, build->mode == BuildModeReleaseSmall ? "-Os" : "-O2");
	}
	if (err == nil && options.Fallbacks) {
		err = add(flags, "-Dcframework_test_fallbacks");
	}

	TargetRefMC target = build->target;
	string mode = BuildModeName(build->mode);
	charArray define = charArrayNew(build->memory, mode.Length);
	if (define.Length != mode.Length) {
		return errors.OutOfMemory;
	}
	for (usize i = 0; i < mode.Length; i++) {
		define.Data[i] = mode.Data[i] == '-' ? '_' : mode.Data[i];
	}
	// each function and object in its own section, and the linker keeps only what is reached: a program carries the
	// code it calls, not every function of every block it includes
	err = err != nil ? err : add(flags, "-ffunction-sections");
	err = err != nil ? err : add(flags, "-fdata-sections");
	err = err != nil ? err : add(&build->linkFlags, strings.Equal(target->Os, NewStringOf("darwin")) ? "-Wl,-dead_strip" : "-Wl,--gc-sections");
	err = err != nil ? err : addJoined(build, flags, "-Dcframework_os_", target->Os);
	if (err == nil && TargetIsUnix(target)) {
		err = add(flags, "-Dcframework_os_unix");
	}
	err = err != nil ? err : addJoined(build, flags, "-Dcframework_arch_", target->Arch);
	err = err != nil ? err : addJoined(build, flags, "-Dcframework_endian_", target->Endian);
	if (err == nil && target->Arm != 0) {
		StringBuilder arm = strings.NewBuilder(build->memory, (StringBuilderOptions){});
		strings.AppendFormat(&arm, "-Dcframework_arm_v{}", FormatInt(target->Arm));
		err = append(flags, strings.Text(&arm));
	}
	err = err != nil ? err : addJoined(build, flags, "-Dcframework_compiler_", build->toolchain.Kind);
	err = err != nil ? err : addJoined(build, flags, "-Dcframework_mode_", (string){define.Data, define.Length});
	StringBuilder root = strings.NewBuilder(build->memory, (StringBuilderOptions){});
	strings.AppendFormat(&root, "-Dcframework_root=\"{}\"", FormatString(build->cframework));  // where the program's cframework is
	err = err != nil ? err : append(flags, strings.Text(&root));
	err = err != nil ? err : addJoined(build, flags, "-I", build->cframework);
	err = err != nil ? err : addJoined(build, flags, "-I", build->project);
	return err;
}

// "linux-amd64-debug", with what makes the variant different: "-clang-c23-fallbacks-asan"
static void nameVariant(BuildRef build) {
	BuildOptions options = build->options;
	string standard = options.Standard.Length > 0 ? options.Standard : NewStringOf("c23");
	StringBuilder folder = strings.NewBuilder(build->memory, (StringBuilderOptions){});
	strings.AppendFormat(&folder, "{}/output/{}-{}", FormatString(build->project), FormatString(build->target->Name),
						FormatString(BuildModeName(build->mode)));
	StringBuilder label = strings.NewBuilder(build->memory, (StringBuilderOptions){});
	strings.AppendFormat(&label, "{} {} {} {}", FormatString(build->target->Name), FormatString(build->toolchain.Kind), FormatString(standard),
						FormatString(BuildModeName(build->mode)));
	if (options.Compiler.Length > 0) {
		strings.AppendFormat(&folder, "-{}", FormatString(filepath.Base(options.Compiler)));
	}
	if (options.Standard.Length > 0) {
		strings.AppendFormat(&folder, "-{}", FormatString(options.Standard));
	}
	if (options.Fallbacks) {
		strings.Append(&folder, NewStringOf("-fallbacks"));
		strings.Append(&label, NewStringOf("+fallbacks"));
	}
	if (options.Sanitizer.Length > 0) {
		bool address = strings.Equal(options.Sanitizer, NewStringOf("address"));
		strings.Append(&folder, address ? NewStringOf("-asan") : NewStringOf("-tsan"));
		strings.Append(&label, address ? NewStringOf(" asan+ubsan") : NewStringOf(" tsan"));
	}
	build->output = strings.Text(&folder);
	build->variant = strings.Text(&label);
}

error PrepareBuild(AllocatorRef shared, AllocatorRef memory, BuildOptions options, BuildRef build) {
	*build = (Build){.shared = shared, .memory = memory, .options = options, .verbose = options.Verbose, .mode = options.Mode};
	error err = os.Getwd(memory, &build->project);
	if (err != nil) {
		return err;
	}
	err = ReadSettings(memory, filepath.Join(memory, build->project, NewStringOf("brick.project")), NewStringOf("program cframework implementation link"),
					   &build->settings);
	if (err != nil) {
		return err;
	}
	build->program = setting(build, "program");
	if (build->program.Length == 0) {
		build->program = filepath.Base(build->project);
	}
	err = findCframework(build);
	if (err != nil) {
		Complain(NewStringOf("brick: cframework was not found: no folder above this one holds it, and brick.project names none\n"));
		return err;
	}
	build->target = options.Target.Length > 0 ? FindTarget(options.Target) : HostTarget();
	if (build->target == nil) {
		StringBuilder message = strings.NewBuilder(memory, (StringBuilderOptions){});
		strings.AppendFormat(&message, "brick: unknown target \"{}\"; run \"brick targets\" to see them\n", FormatString(options.Target));
		Complain(strings.Text(&message));
		return errors.Usage;
	}
	err = FindToolchain(memory, build->target, options.Compiler, options.Zig, &build->toolchain);
	if (err != nil) {
		StringBuilder message = strings.NewBuilder(memory, (StringBuilderOptions){});
		strings.AppendFormat(&message, "brick: nothing here compiles for {}: install zig, or name a compiler in ~/.config/brick/toolchains\n",
							FormatString(build->target->Name));
		Complain(strings.Text(&message));
		return err;
	}
	err = CacheFolder(memory, &build->cache);
	if (err != nil) {
		return err;
	}
	nameVariant(build);
	return setFlags(build);
}
