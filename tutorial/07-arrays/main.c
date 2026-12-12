//
// Step 7 of 10: arrays and lists.
//
// A C array forgets its length once it is passed to a function, and nothing stops a[8] in an array of 8. A cframework
// array is a pointer and a length, {Data, Length}, like a string, and every index is checked: one past the end
// stops the program, naming the index and the length, instead of reading or writing on.
//
// A list is an array that owns its memory and grows as it is appended to, like a C++ vector or a Go slice.
//
// Four words work on every array, list and string, as Go's built-ins do: len(a), at(a, i), part(a, from, to) and
// append(&list, value). at is checked, and it can be assigned to: at(digits, 0) = 7. DefineArray(Point) makes the
// types, PointArray and PointList, and what makes and deletes them: PointListNew, PointListDelete and the rest.
// The built-in types have their array types already, and a file that wants their functions says so once:
// DefineArrayFunctions(int32).
//
// A wrong index is a mistake in the program, not an error to return: it panics, in Debug and ReleaseSafe builds
// (ReleaseFast and ReleaseSmall leave the checks out). Ensure(condition) checks your own assumptions the same way.
//
//		brick build && output/linux-amd64-debug/07-arrays
//		output/linux-amd64-debug/07-arrays 3
//		output/linux-amd64-debug/07-arrays 8
//

#include <cframework/os>
#include <cframework/runtime>
#include <cframework/strconv>
#include <cframework/strings>

typedef struct {
	int32 X;
	int32 Y;
} Point;
DefineRef(Point);
DefineArray(Point);	 // PointArray, PointList and their functions

// the array brings its length: no count beside it
static int64 Sum(int32Array numbers) {
	int64 sum = 0;
	for (usize i = 0; i < len(numbers); i++) {
		sum += at(numbers, i);	// element i, checked
	}
	return sum;
}

error Main() {
	AllocatorRef allocator = runtime.Allocator();
	stringArrayMC arguments = os.Args();

	// an array over a plain C array: nothing is allocated
	int32 storage[] = {3, 1, 4, 1, 5, 9, 2, 6};
	int32Array digits = NewArrayOf(int32, storage);
	os.WriteStdout(strings.Format("{} digits that add up to {}\n", FormatUint(len(digits)), FormatInt(Sum(digits))));
	os.WriteStdout(strings.Format("the last three add up to {}\n", FormatInt(Sum(part(digits, 5, 8)))));	 // the same storage

	// a list of our own type: it grows as points are appended, and is given back at every return
	Deferred(PointListDelete) PointList path = PointListNew(allocator, (ListOptions){});
	for (int32 i = 0; i < 5; i++) {
		error err = append(&path, (Point){i, i * i});	// an error only when memory runs out
		if (err != nil) {
			return err;
		}
	}
	Ensure(len(path) == 5);
	Point last = at(path, len(path) - 1);
	os.WriteStdout(strings.Format("a path of {} points ends at ({}, {})\n", FormatUint(len(path)), FormatInt(last.X), FormatInt(last.Y)));

	// a digit chosen on the command line: try 3, then 8, which is one past the end
	if (len(arguments) > 1) {
		uint64 index = 0;
		error err = strconv.ParseUint(at(arguments, 1), &index);
		if (err != nil) {
			return err;
		}
		os.WriteStdout(strings.Format("digit {}: {}\n", FormatUint(index), FormatInt(at(digits, index))));
	}
	return nil;
}
