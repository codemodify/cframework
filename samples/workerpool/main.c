//
// workerpool: threads for blocking work; each finished job comes back on a channel, or the caller waits for it.
//
//		brick build && output/linux-amd64-debug/workerpool
//

#include <cframework/concurrency/channels>
#include <cframework/concurrency/workers>
#include <cframework/hash/blake3>
#include <cframework/os>
#include <cframework/runtime>
#include <cframework/strings>

typedef struct {
	string Text;
	Hash Digest;  // the job records its own outcome
} Job;
DefineRef(Job);
DefineChannel(Job);

static void HashText(pointer context) {	// on a pool thread: it may block
	JobRef job = context;
	job->Digest = blake3.OfString(job->Text);
}

error Main() {
	AllocatorRef allocator = runtime.Allocator();
	WorkerPoolRef pool = workers.New(allocator, (WorkerPoolOptions){.Name = NewStringOf("hasher")});
	ChannelRef finished = JobChannelNew(allocator, 3);
	if (pool == nil || finished == nil) {
		return errors.OutOfMemory;
	}
	Job jobs[] = {{.Text = NewStringOf("one")}, {.Text = NewStringOf("two")}, {.Text = NewStringOf("three")}};
	error err = nil;
	for (usize i = 0; err == nil && i < 3; i++) {
		JobRef job = &jobs[i];
		err = JobChannelRunOn(pool, HashText, &job, finished);	// job is nil until it comes back
	}
	JobRef back = nil;
	for (usize i = 0; err == nil && i < 3 && JobChannelReceive(finished, &back) == nil; i++) {
		os.WriteStdout(strings.Format("{}: {}\n", FormatString(back->Text), FormatHash(back->Digest)));
	}

	// or wait for it: this thread blocks; a task would wait without holding its loop
	Job single = {.Text = NewStringOf("four")};
	err = err != nil ? err : workers.RunAndWait(pool, HashText, &single);
	if (err == nil) {
		os.WriteStdout(strings.Format("{}: {}\n", FormatString(single.Text), FormatHash(single.Digest)));
	}
	workers.Delete(&pool);	// before the channel it sends on
	channels.Delete(&finished);
	return err;
}
