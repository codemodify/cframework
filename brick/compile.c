#include "brick.h"

#include <cframework/chrono>
#include <cframework/concurrency/atomic>
#include <cframework/concurrency/channels>
#include <cframework/concurrency/workers>
#include <cframework/exec>
#include <cframework/hash/blake3>
#include <cframework/os>
#include <cframework/strings>

// Every file is a WorkerPool job: look in the cache, compile if it is not there, keep the result. Jobs come back
// on a channel with room for all of them, so pool threads never wait; the main thread shows each file's compiler
// output whole as its job comes back, then links once everything is there.

typedef struct {
	BuildRefMC build;
	string source;
	CacheEntry entry;
	bool compiled;			// false: it came from the cache
	error err;
	ProcessResult result;	// what the compiler said
	stringList command;		// what was run, for --verbose
} CompileJob;
DefineRef(CompileJob);
DefineChannel(CompileJob);
DefineArray(CompileJob);

static AtomicUint32 temporaryNumber;

// "<cache>/temporary/<key>-<this run>-<number><suffix>": no two jobs, and no two brick processes, share one
static StringBuilder temporaryPath(AllocatorRef allocator, BuildRefMC build, Hash key, uint32 number, char const* suffix) {
	StringBuilder path = strings.NewBuilder(allocator, (StringBuilderOptions){});
	strings.AppendFormat(&path, "{}/temporary/{}-{}-{}{}", FormatString(build->cache), FormatHash(key), FormatInt(chrono.Now().nanoseconds),
						FormatUint(number), FormatString((string){suffix, strlen(suffix)}));
	return path;
}

static void compileJob(pointer context) {
	CompileJobRef job = context;
	BuildRefMC build = job->build;
	AllocatorRef allocator = build->shared;
	job->err = CacheKey(build, job->source, &job->entry);
	if (job->err != nil || CacheFind(build, &job->entry)) {
		return;
	}
	job->compiled = true;
	uint32 number = atomic.AddUint32(&temporaryNumber, 1);
	StringBuilder objectPath = temporaryPath(allocator, build, job->entry.key, number, ".o");
	StringBuilder dependencyPath = temporaryPath(allocator, build, job->entry.key, number, ".d");
	string object = strings.Text(&objectPath);
	string dependencies = strings.Text(&dependencyPath);

	job->command = stringListNew(allocator, (ListOptions){});
	error err = strings.Full(&objectPath) || strings.Full(&dependencyPath) ? errors.OutOfMemory : nil;
	for (usize i = 0; err == nil && i < build->toolchain.Command.Length; i++) {
		err = append(&job->command, build->toolchain.Command.Data[i]);
	}
	for (usize i = 0; err == nil && i < build->flags.Length; i++) {
		err = append(&job->command, build->flags.Data[i]);
	}
	string const tail[] = {NewStringOf("-MD"), NewStringOf("-MF"), dependencies, NewStringOf("-c"), job->source, NewStringOf("-o"), object};
	for (usize i = 0; err == nil && i < sizeof(tail) / sizeof(tail[0]); i++) {
		err = append(&job->command, tail[i]);
	}
	if (err == nil) {
		ProcessOptions options = {.Arguments = {job->command.Data, job->command.Length}, .Dir = build->project, .Output = exec.OutputCapture};
		err = exec.Run(allocator, options, &job->result);
	}
	if (err == nil && job->result.ExitCode != 0) {
		err = errBuildFailed;
	}
	if (err == nil) {
		err = CacheStore(build, &job->entry, object, dependencies, job->source);
	}
	if (err != nil) {
		(void)!os.Remove(object);
		(void)!os.Remove(dependencies);
	}
	job->err = err;
	strings.DeleteBuilder(&objectPath);
	strings.DeleteBuilder(&dependencyPath);
}

static void sayCommand(AllocatorRef allocator, stringList command) {
	StringBuilder line = strings.NewBuilder(allocator, (StringBuilderOptions){});
	for (usize i = 0; i < command.Length; i++) {
		if (i > 0) {
			strings.Append(&line, NewStringOf(" "));
		}
		strings.Append(&line, command.Data[i]);
	}
	strings.Append(&line, NewStringOf("\n"));
	Say(strings.Text(&line));
}

// compiles every source; false when any failed, with the failures already shown
static error compileAll(BuildRef build, CompileJobArray jobs, usizeRef compiled) {
	WorkerPoolRef pool = workers.New(build->shared, (WorkerPoolOptions){.Name = NewStringOf("compile")});
	ChannelRef finished = CompileJobChannelNew(build->shared, jobs.Length);
	if (pool == nil || finished == nil) {
		workers.Delete(&pool);
		channels.Delete(&finished);
		return errors.OutOfMemory;
	}
	usize queued = 0;
	error err = nil;
	for (usize i = 0; err == nil && i < jobs.Length; i++) {
		CompileJobRef job = &jobs.Data[i];
		err = CompileJobChannelRunOn(pool, compileJob, &job, finished);
		queued += err == nil;
	}
	usize failed = 0;
	for (usize i = 0; i < queued; i++) {
		CompileJobRef job;
		if (CompileJobChannelReceive(finished, &job) != nil) {
			break;
		}
		*compiled += job->compiled;
		if (build->verbose && job->command.Length > 0) {
			sayCommand(build->memory, job->command);
		}
		if (job->result.Output.Length > 0) {
			Complain(job->result.Output);
		}
		if (job->err != nil && job->err != errBuildFailed) {
			StringBuilder message = strings.NewBuilder(build->memory, (StringBuilderOptions){});
			strings.AppendFormat(&message, "brick: {}: {}\n", FormatString(job->source), FormatError(job->err));
			Complain(strings.Text(&message));
		}
		failed += job->err != nil;
		strings.Delete(build->shared, &job->result.Output);
		stringListDelete(&job->command);
	}
	workers.Delete(&pool);
	channels.Delete(&finished);
	if (err != nil) {
		return err;
	}
	return failed > 0 ? errBuildFailed : nil;
}

// links into a new file, then renames it over the program: a failed link leaves the last program as it was.
// Skipped when nothing that goes into it changed, as a stamp next to the program records.
static error linkProgram(BuildRef build, CompileJobArray jobs, boolRef linked) {
	*linked = false;
	Hasher hasher = blake3.NewHasher();
	blake3.Add(&hasher, (byteArrayMC){build->toolchain.Identity.Bytes, sizeof(build->toolchain.Identity.Bytes)});
	for (usize i = 0; i < jobs.Length; i++) {
		blake3.AddString(&hasher, jobs.Data[i].entry.Object);	// named by its contents
		blake3.AddString(&hasher, NewStringOf("\n"));
	}
	for (usize i = 0; i < build->libraries.Length; i++) {
		blake3.AddString(&hasher, build->libraries.Data[i]);
		blake3.AddString(&hasher, NewStringOf("\n"));
	}
	for (usize i = 0; i < build->linkFlags.Length; i++) {
		blake3.AddString(&hasher, build->linkFlags.Data[i]);
		blake3.AddString(&hasher, NewStringOf("\n"));
	}
	StringBuilder stampText = strings.NewBuilder(build->memory, (StringBuilderOptions){});
	strings.AppendFormat(&stampText, "{}\n", FormatHash(blake3.Finish(&hasher)));
	string stamp = strings.Text(&stampText);

	string program = ProgramPath(build, build->program);
	StringBuilder stampName = strings.NewBuilder(build->memory, (StringBuilderOptions){});
	strings.AppendFormat(&stampName, "{}/.{}.link", FormatString(build->output), FormatString(build->program));
	string stampPath = strings.Text(&stampName);
	byteArray previous;
	FileInfo info;
	if (os.ReadFile(build->memory, stampPath, &previous) == nil && strings.Equal(StringOfBytes(previous), stamp) &&
		os.Stat(program, &info) == nil) {
		return nil;
	}

	error err = os.MkdirAll(build->output, (FileOptions){});
	if (err != nil) {
		return err;
	}
	StringBuilder newName = strings.NewBuilder(build->memory, (StringBuilderOptions){});
	strings.AppendFormat(&newName, "{}/.{}.new", FormatString(build->output), FormatString(build->program));
	string fresh = strings.Text(&newName);
	stringList command = stringListNew(build->memory, (ListOptions){});
	for (usize i = 0; err == nil && i < build->toolchain.Command.Length; i++) {
		err = append(&command, build->toolchain.Command.Data[i]);
	}
	for (usize i = 0; err == nil && i < jobs.Length; i++) {
		err = append(&command, jobs.Data[i].entry.Object);
	}
	if (err == nil) {
		err = append(&command, NewStringOf("-o"));
	}
	if (err == nil) {
		err = append(&command, fresh);
	}
	for (usize i = 0; err == nil && i < build->libraries.Length; i++) {
		err = append(&command, build->libraries.Data[i]);
	}
	for (usize i = 0; err == nil && i < build->linkFlags.Length; i++) {
		err = append(&command, build->linkFlags.Data[i]);
	}
	if (err != nil) {
		return err;
	}
	if (build->verbose) {
		sayCommand(build->memory, command);
	}
	ProcessResult result;
	ProcessOptions options = {.Arguments = {command.Data, command.Length}, .Dir = build->project, .Output = exec.OutputCapture};
	err = exec.Run(build->memory, options, &result);
	if (err != nil) {
		return err;
	}
	Complain(result.Output);
	if (result.ExitCode != 0) {
		(void)!os.Remove(fresh);
		return errBuildFailed;
	}
	err = os.Rename(fresh, program);
	if (err == nil) {
		err = os.WriteFileString(stampPath, stamp, (FileOptions){});
	}
	*linked = err == nil;
	return err;
}

string ProgramPath(BuildRefMC build, string program) {
	StringBuilder path = strings.NewBuilder(build->memory, (StringBuilderOptions){});
	strings.AppendFormat(&path, "{}/{}{}", FormatString(build->output), FormatString(program),
						FormatString(strings.Equal(build->target->Os, NewStringOf("windows")) ? NewStringOf(".exe") : NewStringOf("")));
	return strings.Text(&path);
}

error CompileAndLink(BuildRef build) {
	CompileJobArray jobs = CompileJobArrayNew(build->memory, build->sources.Length);
	if (jobs.Length != build->sources.Length) {
		return errors.OutOfMemory;
	}
	for (usize i = 0; i < jobs.Length; i++) {
		jobs.Data[i].build = build;
		jobs.Data[i].source = build->sources.Data[i];
	}
	Instant started = chrono.Now();
	usize compiled = 0;
	error err = compileAll(build, jobs, &compiled);
	bool linked = false;
	if (err == nil) {
		err = linkProgram(build, jobs, &linked);
	}
	if (err == nil && !build->options.Quiet) {
		StringBuilder summary = strings.NewBuilder(build->memory, (StringBuilderOptions){});
		strings.AppendFormat(&summary, "{}: {} files, {} compiled, {} from the cache, {}, in {}\n", FormatString(ProgramPath(build, build->program)),
							FormatUint(jobs.Length), FormatUint(compiled), FormatUint(jobs.Length - compiled),
							FormatString(linked ? NewStringOf("linked") : NewStringOf("up to date")), FormatDuration(chrono.Since(started)));
		Say(strings.Text(&summary));
	}
	return err;
}
