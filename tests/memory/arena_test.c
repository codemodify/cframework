#include <cframework/testing>

#include <cframework/memory>

DefineArrayFunctions(uint32);

typedef struct {
	uint64 Values[4];
} Record;
DefineRef(Record);

Test(cframework/memory, ArenasHandOutZeroedAlignedMemory) {
	MemoryCheckRef check = memory.NewCheck(memory.System());
	ArenaRef arena = memory.NewArena(memory.CheckAllocator(check));
	AllocatorRef allocator = memory.ArenaAllocator(arena);
	byteRef one = NewValue(allocator, byte);
	RecordRef record = NewValue(allocator, Record);
	Check(one != nil && record != nil);
	Check(((uintptr)record % alignof(Record)) == 0);
	Check(record->Values[0] == 0 && record->Values[3] == 0);
	memory.DeleteArena(&arena);
	Check(arena == nil);
	Check(memory.CheckReport(check) == 0);  // every block went back to the parent
	memory.DeleteCheck(&check);
}

Test(cframework/memory, ArenasGrowPastTheirFirstBlock) {
	MemoryCheckRef check = memory.NewCheck(memory.System());
	ArenaRef arena = memory.NewArena(memory.CheckAllocator(check));
	AllocatorRef allocator = memory.ArenaAllocator(arena);
	for (int32 i = 0; i < 1000; i++) {
		RecordRef record = NewValue(allocator, Record);
		Check(record != nil);
		record->Values[0] = (uint64)i;
	}
	byteArray large = byteArrayNew(allocator, 100000);  // larger than any block
	Check(large.Length == 100000);
	memory.DeleteArena(&arena);
	Check(memory.CheckReport(check) == 0);
	memory.DeleteCheck(&check);
}

Test(cframework/memory, ArenasReuseTheLastAllocation) {
	ArenaRef arena = memory.NewArena(memory.System());
	AllocatorRef allocator = memory.ArenaAllocator(arena);
	RecordRef first = NewValue(allocator, Record);
	first->Values[0] = 7;
	DeleteValue(allocator, &first);
	RecordRef second = NewValue(allocator, Record);	// same place, zeroed again
	Check(second->Values[0] == 0);
	memory.DeleteArena(&arena);
}

Test(cframework/memory, ListsInAnArenaGrowInPlace) {
	ArenaRef arena = memory.NewArena(memory.System());
	uint32List values = uint32ListNew(memory.ArenaAllocator(arena), (ListOptions){});
	uint32Ref before = values.Data;
	for (uint32 value = 0; value < 64; value++) {
		Check(append(&values, value) == nil);
	}
	Check(values.Data == before);  // the last allocation grew where it was
	Check(at(values, 63) == 63);
	memory.DeleteArena(&arena);
}

// ~~~~ cleanups for objects that hold OS resources

static int32 cleanupLog[8];
static int32 cleanupCount = 0;

static void RecordCleanup(pointer object) {
	cleanupLog[cleanupCount] = *(int32Ref)object;
	cleanupCount++;
}

Test(cframework/memory, ArenasRunCleanupsNewestFirst) {
	ArenaRef arena = memory.NewArena(memory.System());
	AllocatorRef allocator = memory.ArenaAllocator(arena);
	int32 first = 1;
	int32 second = 2;
	int32 third = 3;
	pointer firstHandle = nil;
	pointer secondHandle = nil;
	pointer thirdHandle = nil;
	Check(memory.AddCleanup(allocator, RecordCleanup, &first, &firstHandle) == nil);
	Check(memory.AddCleanup(allocator, RecordCleanup, &second, &secondHandle) == nil);
	Check(memory.AddCleanup(allocator, RecordCleanup, &third, &thirdHandle) == nil);
	memory.RemoveCleanup(allocator, secondHandle);  // deleted explicitly first: not cleaned up twice
	cleanupCount = 0;
	memory.DeleteArena(&arena);
	Check(cleanupCount == 2);
	Check(cleanupLog[0] == 3 && cleanupLog[1] == 1);
}

Test(cframework/memory, SystemAllocatorTakesNoCleanups) {
	int32 value = 1;
	pointer handle = &value;
	Check(memory.AddCleanup(memory.System(), RecordCleanup, &value, &handle) == nil);
	Check(handle == nil);  // nothing registered: such objects are deleted explicitly
}
