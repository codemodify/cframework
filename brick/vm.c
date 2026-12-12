#include "brick.h"

// brick's Windows test VM: a Windows installed into a qemu disk by brick/windows-vm/ (the answer file, the first
// sign-in script and the agent). Every run of one test batch goes into one boot:
//
//	1. a FAT exchange disk is made (mkfs.fat) with the programs in bin\ and one line per run in brick-jobs.txt; it
//	   reaches Windows as a USB stick, since Windows mounts a FAT disk without a partition table only when it is
//	   removable;
//	2. qemu boots the VM with its system disk in snapshot mode, so the installed Windows never changes;
//	3. Windows signs in by itself, the agent runs every job, writes what each printed and how it ended to the
//	   exchange disk's results\, and turns the VM off;
//	4. brick copies results\ back (mcopy) and fills in the runs.
//
// 64-bit Windows runs 32-bit programs too, so windows-386 uses the same VM. Without the VM (or qemu, or the FAT
// tools) the runs are not run, and the tests count as linked only.

static Duration const bootAllowance = 10 * chrono.Minute;	// booting, signing in, shutting down

static string vmFolder(BuildRefMC build) {
	string base;
	string home;
	if (os.LookupEnv(NewStringOf("XDG_DATA_HOME"), &base) && base.Length > 0) {
		return filepath.Join(build->memory, base, NewStringOf("brick/vms/windows-amd64"));
	}
	if (os.LookupEnv(NewStringOf("HOME"), &home) && home.Length > 0) {
		return filepath.Join(build->memory, home, NewStringOf(".local/share/brick/vms/windows-amd64"));
	}
	return (string){nil, 0};
}

// runs a tool on this machine; nil only when it ran and said yes
static error runTool(BuildRefMC build, stringList command, Duration limit) {
	ProcessRef process;
	error err = exec.New(build->memory, &process,
						   (ProcessOptions){.Arguments = {command.Data, command.Length}, .Output = exec.OutputCaptureSeparately});
	if (err != nil) {
		return err;
	}
	ProcessResult result;
	err = exec.WaitTimeout(process, limit, &result);
	if (err == errors.Timeout) {
		exec.Stop(process);
	}
	exec.Delete(&process);
	if (err == nil && result.ExitCode != 0) {
		Complain(result.ErrorOutput);
		err = errors.System;
	}
	return err;
}

static stringList words(BuildRefMC build, char const* const* list, usize count) {
	stringList command = stringListNew(build->memory, (ListOptions){});
	for (usize i = 0; i < count; i++) {
		(void)!append(&command, (string){list[i], strlen(list[i])});
	}
	return command;
}

// one argument, quoted by the C runtime's rules (as cframework's exec block does for CreateProcess)
static void quoteArgument(StringBuilderRef line, string argument) {
	bool quoted = argument.Length == 0 || strings.Contains(argument, NewStringOf(" ")) || strings.Contains(argument, NewStringOf("\t")) ||
				  strings.Contains(argument, NewStringOf("\""));
	if (!quoted) {
		strings.Append(line, argument);
		return;
	}
	strings.Append(line, NewStringOf("\""));
	usize backslashes = 0;
	for (usize i = 0; i < argument.Length; i++) {
		char c = argument.Data[i];
		if (c == '\\') {
			backslashes++;
			continue;
		}
		for (usize b = 0; b < (c == '"' ? 2 * backslashes + 1 : backslashes); b++) {
			strings.Append(line, NewStringOf("\\"));
		}
		backslashes = 0;
		strings.Append(line, part(argument, i, i + 1));
	}
	for (usize b = 0; b < 2 * backslashes; b++) {
		strings.Append(line, NewStringOf("\\"));
	}
	strings.Append(line, NewStringOf("\""));
}

static bool toolsHere(BuildRefMC build) {
	char const* tools[] = {"qemu-system-x86_64", "mkfs.fat", "mcopy", "mmd"};
	for (usize i = 0; i < 4; i++) {
		string path;
		if (exec.LookPath(build->memory, (string){tools[i], strlen(tools[i])}, &path) != nil) {
			StringBuilder message = strings.NewBuilder(build->memory, (StringBuilderOptions){});
			strings.AppendFormat(&message, "brick: {} is not installed, so the Windows VM cannot run tests\n", FormatString((string){tools[i], strlen(tools[i])}));
			Complain(strings.Text(&message));
			return false;
		}
	}
	return true;
}

static void readResult(BuildRefMC build, string folder, usize index, char const* suffix, stringRef text) {
	StringBuilder name = strings.NewBuilder(build->memory, (StringBuilderOptions){});
	strings.AppendFormat(&name, "{}/results/{}{}", FormatString(folder), FormatUint(index), FormatString((string){suffix, strlen(suffix)}));
	byteArray contents;
	*text = os.ReadFile(build->memory, strings.Text(&name), &contents) == nil ? StringOfBytes(contents) : (string){nil, 0};
}

error RunInWindowsVm(BuildRefMC build, TestRunList runs) {
	string folder = vmFolder(build);
	string disk = folder.Length > 0 ? filepath.Join(build->memory, folder, NewStringOf("disk.qcow2")) : folder;
	FileInfo info;
	if (disk.Length == 0 || os.Stat(disk, &info) != nil || !toolsHere(build)) {
		return nil;	 // no VM here: the tests are linked only
	}

	StringBuilder workName = strings.NewBuilder(build->memory, (StringBuilderOptions){});
	strings.AppendFormat(&workName, "{}/temporary/vm-{}", FormatString(build->cache), FormatInt(chrono.Now().nanoseconds));
	string work = strings.Text(&workName);
	string image = filepath.Join(build->memory, work, NewStringOf("exchange.img"));
	error err = os.MkdirAll(work, (FileOptions){});

	// the exchange disk: big enough for every program, and at least the 64 MB FAT32 wants
	stringList programs = stringListNew(build->memory, (ListOptions){});
	uint64 bytes = 64 * 1024 * 1024;
	for (usize i = 0; err == nil && i < runs.Length; i++) {
		bool seen = false;
		for (usize p = 0; p < programs.Length && !seen; p++) {
			seen = strings.Equal(programs.Data[p], runs.Data[i].Binary);
		}
		if (!seen && os.Stat(runs.Data[i].Binary, &info) == nil) {
			bytes += info.Size;
			err = append(&programs, runs.Data[i].Binary);
		}
	}
	if (err == nil) {
		char const* make[] = {"mkfs.fat", "-C", "-F", "32", "-n", "EXCHANGE"};
		stringList command = words(build, make, 6);
		StringBuilder kilobytes = strings.NewBuilder(build->memory, (StringBuilderOptions){});
		strings.AppendFormat(&kilobytes, "{}", FormatUint(bytes / 1024 + 1));
		err = append(&command, image);
		err = err != nil ? err : append(&command, strings.Text(&kilobytes));
		err = err != nil ? err : runTool(build, command, 1 * chrono.Minute);
	}
	if (err == nil) {
		char const* folderCommand[] = {"mmd", "-i"};
		stringList command = words(build, folderCommand, 2);
		err = append(&command, image);
		err = err != nil ? err : append(&command, NewStringOf("::bin"));
		err = err != nil ? err : runTool(build, command, 1 * chrono.Minute);
	}
	if (err == nil) {
		char const* copy[] = {"mcopy", "-i"};
		stringList command = words(build, copy, 2);
		err = append(&command, image);
		for (usize p = 0; err == nil && p < programs.Length; p++) {
			err = append(&command, programs.Data[p]);
		}
		err = err != nil ? err : append(&command, NewStringOf("::bin/"));
		err = err != nil ? err : runTool(build, command, 5 * chrono.Minute);
	}

	// one line per run: "<number> <seconds allowed> <command line>", `@` standing for the exchange disk
	Duration allowed = bootAllowance;
	StringBuilder jobs = strings.NewBuilder(build->memory, (StringBuilderOptions){});
	for (usize i = 0; i < runs.Length; i++) {
		TestRun run = runs.Data[i];
		strings.AppendFormat(&jobs, "{} {} ", FormatUint(i), FormatInt(run.Limit / chrono.Second));
		StringBuilder program = strings.NewBuilder(build->memory, (StringBuilderOptions){});
		strings.AppendFormat(&program, "@\\bin\\{}", FormatString(filepath.Base(run.Binary)));
		quoteArgument(&jobs, strings.Text(&program));
		for (usize a = 0; a < run.Arguments.Length; a++) {
			strings.Append(&jobs, NewStringOf(" "));
			quoteArgument(&jobs, run.Arguments.Data[a]);
		}
		strings.Append(&jobs, NewStringOf("\r\n"));
		allowed += run.Limit;
	}
	string jobsFile = filepath.Join(build->memory, work, NewStringOf("brick-jobs.txt"));
	err = err != nil ? err : os.WriteFileString(jobsFile, strings.Text(&jobs), (FileOptions){});
	if (err == nil) {
		char const* copy[] = {"mcopy", "-i"};
		stringList command = words(build, copy, 2);
		err = append(&command, image);
		err = err != nil ? err : append(&command, jobsFile);
		err = err != nil ? err : append(&command, NewStringOf("::brick-jobs.txt"));
		err = err != nil ? err : runTool(build, command, 1 * chrono.Minute);
	}

	// the boot: the system disk in snapshot mode, the exchange disk second; off when the agent is done
	if (err == nil) {
		usize processors = threads.ProcessorCount() < 4 ? threads.ProcessorCount() : 4;
		StringBuilder smp = strings.NewBuilder(build->memory, (StringBuilderOptions){});
		strings.AppendFormat(&smp, "{}", FormatUint(processors));
		StringBuilder system = strings.NewBuilder(build->memory, (StringBuilderOptions){});
		strings.AppendFormat(&system, "file={},if=none,id=system,format=qcow2,snapshot=on", FormatString(disk));
		StringBuilder exchange = strings.NewBuilder(build->memory, (StringBuilderOptions){});
		strings.AppendFormat(&exchange, "file={},if=none,id=exchange,format=raw", FormatString(image));
		char const* qemu[] = {"qemu-system-x86_64", "-name", "brick-windows-test", "-machine", "q35", "-accel", "kvm", "-accel", "tcg",
							  "-cpu", "max", "-m", "4096", "-nic", "none", "-display", "none", "-rtc", "base=utc", "-no-reboot", "-smp"};
		stringList command = words(build, qemu, sizeof(qemu) / sizeof(qemu[0]));
		string const rest[] = {strings.Text(&smp), NewStringOf("-drive"), strings.Text(&system), NewStringOf("-device"),
							   NewStringOf("ide-hd,drive=system,bus=ide.0"), NewStringOf("-drive"), strings.Text(&exchange),
							   NewStringOf("-device"), NewStringOf("qemu-xhci,id=usb"), NewStringOf("-device"),
							   NewStringOf("usb-storage,bus=usb.0,drive=exchange,removable=on")};
		for (usize i = 0; err == nil && i < sizeof(rest) / sizeof(rest[0]); i++) {
			err = append(&command, rest[i]);
		}
		if (build->verbose) {
			Say(NewStringOf("brick: booting the Windows VM for the tests\n"));
		}
		err = err != nil ? err : runTool(build, command, allowed);
	}
	if (err == nil) {
		char const* copy[] = {"mcopy", "-s", "-i"};
		stringList command = words(build, copy, 3);
		err = append(&command, image);
		err = err != nil ? err : append(&command, NewStringOf("::results"));
		err = err != nil ? err : append(&command, work);
		err = err != nil ? err : runTool(build, command, 5 * chrono.Minute);
	}
	for (usize i = 0; err == nil && i < runs.Length; i++) {
		TestRunRef run = &runs.Data[i];
		string ended;
		readResult(build, work, i, ".exit", &ended);
		ended = strings.TrimSpace(ended);
		if (ended.Length == 0 || strings.Equal(ended, NewStringOf("error"))) {
			run->Err = errors.System;  // the agent could not start it
			continue;
		}
		run->Ran = true;
		run->TimedOut = strings.Equal(ended, NewStringOf("timeout"));
		int64 code = -1;
		if (!run->TimedOut) {
			(void)!strconv.ParseInt(ended, &code);
		}
		run->ExitCode = (int32)code;
		readResult(build, work, i, ".out", &run->Output);
		readResult(build, work, i, ".err", &run->ErrorOutput);
	}
	(void)!os.RemoveAll(work);
	if (err != nil) {
		StringBuilder message = strings.NewBuilder(build->memory, (StringBuilderOptions){});
		strings.AppendFormat(&message, "brick: the Windows VM could not run the tests: {}\n", FormatError(err));
		Complain(strings.Text(&message));
		for (usize i = 0; i < runs.Length; i++) {
			runs.Data[i].Err = err;
		}
	}
	return nil;
}
