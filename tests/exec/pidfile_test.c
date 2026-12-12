#include <cframework/testing>

#include <cframework/exec>
#include <cframework/memory>
#include <cframework/os>
#include <cframework/strconv>

#include <stdio.h>

#if defined(cframework_os_windows)
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
static uint64 ThisProcess(void) { return GetCurrentProcessId(); }
#else
#include <unistd.h>
static uint64 ThisProcess(void) { return (uint64)getpid(); }
#endif

typedef struct {
	char text[1024];
} TestPath;

static string Place(TestPath* path, char const* name) {
	string folder = testing.TempDir();
	snprintf(path->text, sizeof(path->text), "%.*s/%s", (int)folder.Length, folder.Data, name);
	return (string){path->text, strlen(path->text)};
}

// the id the file holds, or 0
static uint64 IdIn(string path) {
	byteArray contents;
	if (os.ReadFile(memory.System(), path, &contents) != nil) {
		return 0;
	}
	uint64 id = 0;
	error err = strconv.ParseUint(strings.TrimSpace(StringOfBytes(contents)), &id);
	byteArrayDelete(memory.System(), &contents);
	return err == nil ? id : 0;
}

Test(cframework/exec, APidFileHoldsTheIdAndRefusesASecondCopy) {
	TestPath place;
	string path = Place(&place, "running.pid");
	PidFileRef held;
	Check(exec.HoldPidFile(memory.System(), path, &held) == nil);
	Check(IdIn(path) == ThisProcess());	 // readable while held

	PidFileRef second = nil;
	Check(exec.HoldPidFile(memory.System(), path, &second) == errors.AlreadyExists);  // even from the same process
	Check(second == nil);
	Check(IdIn(path) == ThisProcess());	 // and not emptied by the attempt

	exec.ReleasePidFile(&held);
	Check(held == nil);
	FileInfo info;
	Check(os.Stat(path, &info) == errors.NotFound);	// removed

	Check(exec.HoldPidFile(memory.System(), path, &held) == nil);  // free again
	exec.ReleasePidFile(&held);
}

Test(cframework/exec, AFileACrashLeftIsTakenOver) {
	TestPath place;
	string path = Place(&place, "stale.pid");
	Check(os.WriteFileString(path, NewStringOf("99999999 and more that is longer than an id\n"), (FileOptions){}) == nil);
	PidFileRef held;
	Check(exec.HoldPidFile(memory.System(), path, &held) == nil);
	Check(IdIn(path) == ThisProcess());	 // the old text is gone, not just written over at the start
	exec.ReleasePidFile(&held);
}

Test(cframework/exec, PidFileProblemsAreErrors) {
	TestPath place;
	PidFileRef held = nil;
	Check(exec.HoldPidFile(memory.System(), Place(&place, "no/such/folder.pid"), &held) == errors.NotFound);
	Check(held == nil);

	MemoryCheckRef check = memory.NewCheck(memory.System());
	for (usize failing = 1; failing <= 3; failing++) {
		memory.CheckFailAllocation(check, failing);
		error err = exec.HoldPidFile(memory.CheckAllocator(check), Place(&place, "memory.pid"), &held);
		Check(err == nil || err == errors.OutOfMemory);
		exec.ReleasePidFile(&held);
	}
	Check(memory.CheckReport(check) == 0);
	memory.DeleteCheck(&check);
}

Test(cframework/exec, AnArenaLetsItsPidFileGo) {
	TestPath place;
	string path = Place(&place, "arena.pid");
	ArenaRef arena = memory.NewArena(memory.System());
	PidFileRef held;
	Check(exec.HoldPidFile(memory.ArenaAllocator(arena), path, &held) == nil);
	memory.DeleteArena(&arena);	 // lets go, leaves the file: only ReleasePidFile removes it
	PidFileRef again;
	Check(exec.HoldPidFile(memory.System(), path, &again) == nil);
	exec.ReleasePidFile(&again);
}
