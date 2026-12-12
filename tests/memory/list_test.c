#include <cframework/testing>

#include <cframework/memory>
#include <cframework/strings>

DefineArrayFunctions(int32);
DefineArrayFunctions(int64);
DefineArrayFunctions(uint16);
DefineArrayFunctions(uint32);

Test(cframework/memory, ListsGrowByDoubling) {
	MemoryCheckRef check = memory.NewCheck(memory.System());
	AllocatorRef allocator = memory.CheckAllocator(check);
	uint32List ports = uint32ListNew(allocator, (ListOptions){});
	Check(ports.Length == 0 && ports.Capacity == 4);
	for (uint32 port = 1; port <= 9; port++) {
		Check(append(&ports, port) == nil);
	}
	Check(ports.Length == 9 && ports.Capacity == 16);  // 4, 8, 16
	Check(at(ports, 0) == 1 && at(ports, 8) == 9);
	uint32ListDelete(&ports);
	Check(ports.Data == nil && ports.Length == 0);
	Check(memory.CheckReport(check) == 0);
	memory.DeleteCheck(&check);
}

Test(cframework/memory, ListsCanGrowByAFixedStep) {
	MemoryCheckRef check = memory.NewCheck(memory.System());
	AllocatorRef allocator = memory.CheckAllocator(check);
	byteList bytes = byteListNew(allocator, (ListOptions){.Capacity = 3, .GrowBy = 5});
	for (byte value = 0; value < 9; value++) {
		Check(append(&bytes, value) == nil);
	}
	Check(bytes.Capacity == 13);  // 3, 8, 13
	byteListDelete(&bytes);
	memory.DeleteCheck(&check);
}

Test(cframework/memory, ListsStopAtTheirLimit) {
	MemoryCheckRef check = memory.NewCheck(memory.System());
	AllocatorRef allocator = memory.CheckAllocator(check);
	int32List values = int32ListNew(allocator, (ListOptions){.Capacity = 2, .Limit = 5});
	for (int32 value = 0; value < 5; value++) {
		Check(append(&values, value) == nil);
	}
	Check(append(&values, 99) == memory.ErrFull);
	Check(values.Length == 5 && at(values, 4) == 4);
	int32ListDelete(&values);
	memory.DeleteCheck(&check);
}

Test(cframework/memory, ListsStartInExistingStorageThenMove) {
	MemoryCheckRef check = memory.NewCheck(memory.System());
	AllocatorRef allocator = memory.CheckAllocator(check);
	uint16 storage[2];
	uint16List values = uint16ListOf(NewArrayOf(uint16, storage), allocator, (ListOptions){});
	Check(append(&values, 10) == nil);
	Check(append(&values, 20) == nil);
	Check(values.Data == storage);	// still in the caller's storage
	Check(append(&values, 30) == nil);
	Check(values.Data != storage);	// moved to the allocator
	Check(at(values, 0) == 10 && at(values, 2) == 30);
	uint16ListDelete(&values);  // frees the allocator's memory, never the caller's storage
	Check(memory.CheckReport(check) == 0);
	memory.DeleteCheck(&check);
}

Test(cframework/memory, ListsInStorageWithoutAnAllocatorReportFull) {
	uint16 storage[2];
	uint16List values = uint16ListOf(NewArrayOf(uint16, storage), nil, (ListOptions){});
	Check(append(&values, 1) == nil);
	Check(append(&values, 2) == nil);
	Check(append(&values, 3) == memory.ErrFull);
	Check(values.Length == 2);
	uint16ListDelete(&values);
}

typedef struct {
	string Host;
	uint16 Port;
} Address;
DefineRef(Address);
DefineArray(Address);

Test(cframework/memory, ListsHoldStructs) {
	MemoryCheckRef check = memory.NewCheck(memory.System());
	AllocatorRef allocator = memory.CheckAllocator(check);
	AddressList addresses = AddressListNew(allocator, (ListOptions){});
	Address relay = {NewStringOf("relay.example.com"), 5959};
	Check(append(&addresses, relay) == nil);
	Check(strings.Equal(at(addresses, 0).Host, NewStringOf("relay.example.com")));
	Check(at(addresses, 0).Port == 5959);
	AddressArrayMC view = AddressListView(&addresses);  // the elements, read-only, for the array functions
	Check(view.Length == 1);
	AddressListDelete(&addresses);
	memory.DeleteCheck(&check);
}

static void FillAndForget(AllocatorRef allocator) {
	Deferred(int64ListDelete) int64List values = int64ListNew(allocator, (ListOptions){});
	for (int64 value = 0; value < 100; value++) {
		if (append(&values, value) != nil) {
			return;
		}
	}
}

Test(cframework/memory, DeferredDeletesLists) {
	MemoryCheckRef check = memory.NewCheck(memory.System());
	FillAndForget(memory.CheckAllocator(check));
	Check(memory.CheckReport(check) == 0);
	memory.DeleteCheck(&check);
}

Test(cframework/memory, AppendTakesSeveralValuesAllOrNone) {
	MemoryCheckRef check = memory.NewCheck(memory.System());
	AllocatorRef allocator = memory.CheckAllocator(check);
	uint16List ports = uint16ListNew(allocator, (ListOptions){.Limit = 4});
	Check(append(&ports, 22, 80, 443) == nil);
	Check(len(ports) == 3 && at(ports, 0) == 22 && at(ports, 2) == 443);
	Check(append(&ports, 5959, 5960) == memory.ErrFull);  // one would fit, so neither is taken
	Check(len(ports) == 3);
	Check(append(&ports, 5959) == nil);
	at(ports, 3) += 1;	// a list's elements are assignable too
	Check(at(ports, 3) == 5960);
	uint16ListDelete(&ports);
	Check(memory.CheckReport(check) == 0);
	memory.DeleteCheck(&check);
}

Test(cframework/memory, AtPanicsOutsideTheList) {
	byte storage[4];
	byteList bytes = byteListOf(NewArrayOf(byte, storage), nil, (ListOptions){});
	Check(append(&bytes, 7) == nil);
	CheckPanics("index 1 out of range, length 1", (void)at(bytes, 1));	// the length, not the capacity
	byteListDelete(&bytes);
}

Test(cframework/memory, ListAppendReportsOutOfMemory) {
	MemoryCheckRef check = memory.NewCheck(memory.System());
	AllocatorRef allocator = memory.CheckAllocator(check);
	byteList bytes = byteListNew(allocator, (ListOptions){.Capacity = 1});
	Check(append(&bytes, 1) == nil);
	memory.CheckFailAllocation(check, 1);
	Check(append(&bytes, 2) == errors.OutOfMemory);
	Check(bytes.Length == 1 && at(bytes, 0) == 1);	 // nothing lost
	Check(append(&bytes, 3) == nil);
	byteListDelete(&bytes);
	Check(memory.CheckReport(check) == 0);
	memory.DeleteCheck(&check);
}
