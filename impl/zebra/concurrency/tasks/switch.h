#ifndef cframework_impl_zebra_concurrency_task_switch_h
#define cframework_impl_zebra_concurrency_task_switch_h

// Switching between stacks: one small routine per CPU in switch.c, as Boost.Context and minicoro do. Windows uses
// fibers instead (task_windows.c).

#include <cframework/types>

// saves the registers the CPU's calling convention says a function must keep on the current stack, stores the stack
// pointer in *from, then takes up the context saved at `to`: as if its own call to cframeworkTaskSwitch returned
[[gnu::visibility("hidden")]] void cframeworkTaskSwitch(pointer* from, pointer to);

// the stack pointer for a fresh context on the stack ending at `top` (its highest address): the first switch to it
// calls entry(argument), which must never return
pointer cframeworkTaskStack(pointer top, void (*entry)(pointer argument), pointer argument);

#endif
