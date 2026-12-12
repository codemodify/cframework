//
// cframework at a glance. Read it top to bottom.
//
//		brick build && output/linux-amd64-debug/tour
//

#include <cframework/concurrency/channels>
#include <cframework/os>
#include <cframework/runtime>
#include <cframework/strings>

typedef struct {
	int32 X;
	int32 Y;
} Point;

DefineRef(Point);	   // PointRef: a pointer to a Point
DefineArray(Point);	   // PointList: a list of Points
DefineChannel(Point);  // PointChannel...: sends Points between threads

error Main() {
	AllocatorRef allocator = runtime.Allocator();

	// numbers: the name says the size
	int32 degrees = -5;
	uint64 big = 5000000000;
	float64 pi = 3.14;
	bool ready = true;
	os.WriteStdout(strings.Format("{} {} {} {}\n", FormatInt(degrees), FormatUint(big), FormatFloat(pi, 2), FormatBool(ready)));

	// a pointer is a Ref
	int32Ref where = &degrees;
	*where = 20;
	os.WriteStdout(strings.Format("degrees is now {}\n", FormatInt(degrees)));

	// two letters say what can change: first the pointer, then the value. M: mutable, C: constant
	int32 low = 1;
	int32 high = 9;
	int32RefMM mm = &low;  // pointer yes, value yes: the same as int32Ref
	int32RefMC mc = &low;  // pointer yes, value no
	int32RefCM cm = &low;  // pointer no,  value yes
	int32RefCC cc = &low;  // pointer no,  value no

	*mm = 2;	 // the value, through mm
	mm = &high;	 // the pointer: mm now looks at high
	mc = &high;	 // *mc = 3;   does not compile
	*cm = 4;	 // cm = &high; does not compile
				 // *cc = 5;   cc = &high; neither compiles
	os.WriteStdout(strings.Format("mm {}, mc {}, cm {}, cc {}\n", FormatInt(*mm), FormatInt(*mc), FormatInt(*cm), FormatInt(*cc)));

	// a string knows its length
	string name = S("hello world");
	string first = part(name, 0, 5);  // a view: nothing is copied
	os.WriteStdout(strings.Format("\"{}\" has {} bytes, the first 5 are \"{}\"\n", FormatString(name), FormatUint(len(name)), FormatString(first)));

	// an array knows its length too
	int32 storage[] = {10, 20, 30};
	int32Array numbers = NewArrayOf(int32, storage);
	at(numbers, 0) = 11;  // checked: a wrong index stops the program
	os.WriteStdout(strings.Format("{} numbers, the first is {}\n", FormatUint(len(numbers)), FormatInt(at(numbers, 0))));

	// a list grows
	Deferred(PointListDelete) PointList path = PointListNew(allocator, (ListOptions){});  // deleted when Main returns
	error err = append(&path, (Point){1, 2});
	if (err != nil) {
		return err;
	}
	os.WriteStdout(strings.Format("the path has {} point\n", FormatUint(len(path))));

	// memory: ask for it, use it, give it back
	PointRef point = NewValue(allocator, Point);  // starts as zeros
	if (point == nil) {
		return errors.OutOfMemory;
	}
	point->X = 7;
	os.WriteStdout(strings.Format("the point is ({}, {})\n", FormatInt(point->X), FormatInt(point->Y)));
	DeleteValue(allocator, &point);	 // point is nil now

	// errors are values: compare them with ==
	byteArray contents = {};
	err = os.ReadFile(allocator, S("no-such-file.txt"), &contents);
	if (err == errors.NotFound) {
		os.WriteStdout(strings.Format("no-such-file.txt: {}\n", FormatError(err)));
	}

	// a channel passes values along, usually from one thread to another
	Deferred(channels, Delete) ChannelRef channel = PointChannelNew(allocator, 1);	// room for 1
	if (channel == nil) {
		return errors.OutOfMemory;
	}
	Point home = {3, 4};
	PointRef sent = &home;
	PointRef received = nil;
	PointChannelSend(channel, &sent);  // sent is nil now: whoever receives it has it
	err = PointChannelReceive(channel, &received);
	if (err != nil) {
		return err;
	}
	os.WriteStdout(strings.Format("received ({}, {})\n", FormatInt(received->X), FormatInt(received->Y)));

	return nil;	 // all went well
}
