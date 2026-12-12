#include <cframework/testing>

#include <cframework/memory>

DefineArrayFunctions(uint32);
DefineArrayFunctions(uint64);

typedef struct {
	int32 Retries;
	uint64 BytesSent;
	string Name;
} Session;
DefineRef(Session);

// a struct with a stricter alignment than calloc gives
typedef struct {
	byte Bytes[64];
} __attribute__((aligned(64))) Wide;
DefineRef(Wide);

// ~~~~ the system allocator

Test(cframework/memory, NewGivesZeroedMemory) {
	AllocatorRef allocator = memory.System();
	SessionRef session = NewValue(allocator, Session);
	Check(session != nil);
	Check(session->Retries == 0 && session->BytesSent == 0 && session->Name.Data == nil);
	session->Retries = 3;
	DeleteValue(allocator, &session);
	Check(session == nil);
	DeleteValue(allocator, &session);  // deleting nil does nothing
	Check(session == nil);
}

Test(cframework/memory, NewHonoursStricterAlignment) {
	AllocatorRef allocator = memory.System();
	WideRef wide = NewValue(allocator, Wide);
	Check(wide != nil);
	Check(((uintptr)wide & 63) == 0);
	Check(wide->Bytes[0] == 0 && wide->Bytes[63] == 0);
	DeleteValue(allocator, &wide);
}

Test(cframework/memory, ArrayNewGivesZeroedElements) {
	AllocatorRef allocator = memory.System();
	uint32Array ports = uint32ArrayNew(allocator, 8);
	Check(ports.Data != nil && ports.Length == 8);
	Check(at(ports, 0) == 0 && at(ports, 7) == 0);
	at(ports, 7) = 22;
	uint32ArrayDelete(allocator, &ports);
	Check(ports.Data == nil && ports.Length == 0);
}

Test(cframework/memory, NewArrayOfNothingIsEmpty) {
	uint32Array none = uint32ArrayNew(memory.System(), 0);
	Check(none.Data == nil && none.Length == 0);
	uint32ArrayDelete(memory.System(), &none);
}

Test(cframework/memory, ASizeThatOverflowsIsOutOfMemory) {
	uint64Array huge = uint64ArrayNew(memory.System(), usizeMax / 4);  // count * 8 overflows
	Check(huge.Data == nil && huge.Length == 0);
}

// ~~~~ the memory check

Test(cframework/memory, MemoryCheckCountsLeaks) {
	MemoryCheckRef check = memory.NewCheck(memory.System());
	AllocatorRef allocator = memory.CheckAllocator(check);
	SessionRef kept = NewValue(allocator, Session);
	SessionRef freed = NewValue(allocator, Session);
	DeleteValue(allocator, &freed);
	Check(memory.CheckReport(check) == 1);  // also prints the leak, with where it was allocated
	DeleteValue(allocator, &kept);
	Check(memory.CheckReport(check) == 0);
	memory.DeleteCheck(&check);
	Check(check == nil);
}

Test(cframework/memory, MemoryCheckGivesZeroedAlignedMemory) {
	MemoryCheckRef check = memory.NewCheck(memory.System());
	AllocatorRef allocator = memory.CheckAllocator(check);
	WideRef wide = NewValue(allocator, Wide);
	Check(((uintptr)wide & 63) == 0 && wide->Bytes[0] == 0 && wide->Bytes[63] == 0);
	DeleteValue(allocator, &wide);
	memory.DeleteCheck(&check);
}

Test(cframework/memory, MemoryCheckCatchesADoubleFree) {
	MemoryCheckRef check = memory.NewCheck(memory.System());
	AllocatorRef allocator = memory.CheckAllocator(check);
	SessionRef session = NewValue(allocator, Session);
	SessionRef copy = session;
	DeleteValue(allocator, &session);
	CheckPanics("freed twice: ", DeleteValue(allocator, &copy));
	memory.DeleteCheck(&check);
}

Test(cframework/memory, MemoryCheckCatchesAWriteBeyondTheEnd) {
	MemoryCheckRef check = memory.NewCheck(memory.System());
	AllocatorRef allocator = memory.CheckAllocator(check);
	byteArray bytes = byteArrayNew(allocator, 10);
	bytes.Data[10] = 1;	 // one past the end, without at's check
	CheckPanics("written past the end of a block: 10 bytes allocated ", byteArrayDelete(allocator, &bytes));
	memory.DeleteCheck(&check);
}

Test(cframework/memory, MemoryCheckCatchesAWriteBeforeTheStart) {
	MemoryCheckRef check = memory.NewCheck(memory.System());
	AllocatorRef allocator = memory.CheckAllocator(check);
	byteArray bytes = byteArrayNew(allocator, 10);
	bytes.Data[-1] = 1;
	CheckPanics("written before the start of a block", byteArrayDelete(allocator, &bytes));
	memory.DeleteCheck(&check);
}

Test(cframework/memory, MemoryCheckCatchesTheWrongSize) {
	MemoryCheckRef check = memory.NewCheck(memory.System());
	AllocatorRef allocator = memory.CheckAllocator(check);
	byteArray bytes = byteArrayNew(allocator, 10);
	byteArray part = part(bytes, 0, 4);
	CheckPanics("freed with the wrong size: 10 bytes allocated ", byteArrayDelete(allocator, &part));
	byteArrayDelete(allocator, &bytes);
	memory.DeleteCheck(&check);
}

Test(cframework/memory, MemoryCheckCatchesAWriteAfterFree) {
	MemoryCheckRef check = memory.NewCheck(memory.System());
	AllocatorRef allocator = memory.CheckAllocator(check);
	SessionRef session = NewValue(allocator, Session);
	SessionRef stale = session;
	DeleteValue(allocator, &session);
	stale->Retries = 9;	 // a second copy of the pointer, used after the delete
	CheckPanics("use after free: ", memory.DeleteCheck(&check));	// found when the held block goes back
}

Test(cframework/memory, MemoryCheckCanFailAnAllocation) {
	MemoryCheckRef check = memory.NewCheck(memory.System());
	AllocatorRef allocator = memory.CheckAllocator(check);
	memory.CheckFailAllocation(check, 2);
	SessionRef first = NewValue(allocator, Session);
	SessionRef second = NewValue(allocator, Session);
	SessionRef third = NewValue(allocator, Session);
	Check(first != nil && second == nil && third != nil);
	DeleteValue(allocator, &first);
	DeleteValue(allocator, &third);
	Check(memory.CheckReport(check) == 0);
	memory.DeleteCheck(&check);
}
