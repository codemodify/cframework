//
// memory: allocators passed explicitly and zeroed memory; values, arrays and lists of any type; arenas; and the
// memory check, which reports what was never given back.
//
//		brick build && output/linux-amd64-debug/memory
//

#include <cframework/memory>
#include <cframework/os>
#include <cframework/runtime>
#include <cframework/strings>

typedef struct {
	int32 X;
	int32 Y;
} Point;
DefineRef(Point);
DefineArray(Point);			   // PointArray, PointList and their functions: PointArrayNew, PointListNew, ...
DefineArrayFunctions(uint32);  // a built-in type's: byte, char and string have theirs already

// in Debug, the program's allocator is a memory check: whatever is not given back is reported when the program ends
error Main() {
	AllocatorRef allocator = runtime.Allocator();
	// one value, zeroed; deleting sets the reference to nil
	PointRef origin = NewValue(allocator, Point);
	if (origin == nil) {
		return errors.OutOfMemory;
	}
	os.WriteStdout(strings.Format("a new point is at ({}, {})\n", FormatInt(origin->X), FormatInt(origin->Y)));
	DeleteValue(allocator, &origin);

	// an array knows its length, and every index is checked: one past the end panics instead of reading on
	auto ports = uint32ArrayNew(allocator, 4);
	if (len(ports) != 4) {
		return errors.OutOfMemory;
	}
	uint32 known[] = {22, 80, 443, 5959};
	uint32ArrayCopy(ports, uint32ArrayView(NewArrayOf(uint32, known)));
	auto web = part(ports, 1, 3);  // the same storage, no copy
	os.WriteStdout(strings.Format("{} ports; the web's are {} and {}\n", FormatUint(len(ports)), FormatUint(at(web, 0)),
				  FormatUint(at(web, 1))));
	uint32ArrayDelete(allocator, &ports);

	// a list grows as it is appended to; a type of the program's own has the same functions
	Deferred(PointListDelete) PointList path = PointListNew(allocator, (ListOptions){});
	for (int32 i = 0; i < 5; i++) {
		error err = append(&path, (Point){i, i * i});
		if (err != nil) {
			return err;
		}
	}
	Point last = at(path, len(path) - 1);
	os.WriteStdout(strings.Format("a path of {} points ends at ({}, {})\n", FormatUint(len(path)), FormatInt(last.X), FormatInt(last.Y)));

	// an arena: allocation is a pointer bump, and one call gives everything back
	Deferred(memory, DeleteArena) ArenaRef arena = memory.NewArena(allocator);
	if (arena == nil) {
		return errors.OutOfMemory;
	}
	auto scratch = memory.ArenaAllocator(arena);
	for (int32 i = 0; i < 1000; i++) {
		if (NewValue(scratch, Point) == nil) {
			return errors.OutOfMemory;
		}
	}
	os.WriteStdout(strings.Format("1000 points from an arena, given back together when it goes\n"));

	// the memory check on its own: it reports on standard error what was never given back
	MemoryCheckRef check = memory.NewCheck(memory.System());
	PointRef forgotten = NewValue(memory.CheckAllocator(check), Point);
	(void)forgotten;
	os.WriteStdout(strings.Format("the memory check found {} block never given back\n", FormatUint(memory.CheckReport(check))));
	memory.DeleteCheck(&check);
	return nil;
}
