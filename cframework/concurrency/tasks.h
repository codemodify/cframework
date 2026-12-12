#ifndef cframework_concurrency_tasks_h
#define cframework_concurrency_tasks_h

//
// cframework/concurrency/tasks: Go-style tasks on an event loop. The code reads top to bottom; a call that waits
// lets the loop's other tasks run.
// design.md section 12 ("Task"); under-the-hood.md section 20.
//
//		static error RunSession(pointer context) {
//			SessionRef session = context;
//			error err = net.Connect(session->socket, session->relay);	// this task waits; the loop's others run
//			err = err != nil ? err : net.SendString(session->socket, hello, nil);
//			err = err != nil ? err : net.Receive(session->socket, session->buffer, &count);
//			return err;
//		}
//
//		TaskRef session = tasks.New(loop, RunSession, &s, (TaskOptions){.Name = NewStringOf("session")});
//		error err = eventloop.Run(loop);	// until every task has ended
//
// Inside a task these wait without holding up the loop: every socket call, chrono.Sleep, dns.Lookup, the typed
// channel calls, tasks.Wait and workers.RunAndWait. Anything else (files, exec.Wait, locks) holds the loop's thread
// as on a plain thread; in Debug a task that keeps it for more than 100 ms is reported.
//
// A task belongs to its loop's thread: tasks of one loop take turns and share data without locks. For more cores,
// run more loops, one per thread.
//

#include <cframework/concurrency/eventloop>
#include <cframework/memory>
#include <cframework/types>

typedef error (*TaskCode)(pointer context);

typedef struct {
	string Name;	  // in Debug reports
	usize StackSize;  // 0: 64 KB; at least 16 KB. A page that cannot be touched lies below it: an overflow crashes at once
} TaskOptions;	// the zero value means all defaults

typedef struct Task Task;  // contents private to the implementation
DefineRef(Task);

// starts `code(context)` on the loop, the next time it runs; on the loop's thread. nil: out of memory.
TaskRef cframework_tasks_New(EventLoopRef loop, TaskCode code, pointer context, TaskOptions options);

// the same, for a task nobody waits for: it frees itself when it ends. In Debug, an error it returns other than
// errors.Cancelled is reported on standard error. nil, or errors.OutOfMemory.
[[nodiscard]] error cframework_tasks_Go(EventLoopRef loop, TaskCode code, pointer context, TaskOptions options);

// from another task of the loop: waits until `task` has ended, and gives its error
[[nodiscard]] error cframework_tasks_Wait(TaskRef task);

// from then on every waiting call of `task` returns errors.Cancelled at once, the one it waits in now included, so it
// ends through its normal error paths; its cleanup cannot hang. Nothing else stops a task.
void cframework_tasks_Cancel(TaskRef task);

// frees an ended task; a running one is cancelled, and frees itself when it ends. Sets the reference to nil; usable
// with Deferred.
void cframework_tasks_Delete(TaskRefRef task);

// lets the loop's other tasks run, then goes on; nothing outside a task
void cframework_tasks_Yield(void);

// ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~
// The package: cframework_tasks_<Name> above is called or read as tasks.<Name>. The table is constant, so an
// optimised build calls the functions directly and folds the constants.

typedef struct {
	typeof(cframework_tasks_New)* New;
	typeof(cframework_tasks_Go)* Go cframeworkMustUse;
	typeof(cframework_tasks_Wait)* Wait cframeworkMustUse;
	typeof(cframework_tasks_Cancel)* Cancel;
	typeof(cframework_tasks_Delete)* Delete;
	typeof(cframework_tasks_Yield)* Yield;
} cframeworkTasksPackage;

[[maybe_unused]] static cframeworkTasksPackage const tasks = {
	.New = cframework_tasks_New,
	.Go = cframework_tasks_Go,
	.Wait = cframework_tasks_Wait,
	.Cancel = cframework_tasks_Cancel,
	.Delete = cframework_tasks_Delete,
	.Yield = cframework_tasks_Yield,
};

#endif
