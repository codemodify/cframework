#include <cframework/testing>

#include <cframework/memory>

DefineArrayFunctions(int16);
DefineArrayFunctions(uint32);

// the built-ins len, at and part on arrays, and the functions DefineArray makes, on the built-in types; lists are in
// list_test.c

Test(cframework/memory, AtReadsAndWrites) {
	uint32 storage[3] = {10, 20, 30};
	uint32Array values = NewArrayOf(uint32, storage);
	Check(at(values, 0) == 10 && at(values, 2) == 30);
	at(values, 1) = 21;
	Check(storage[1] == 21);

	uint32ArrayCM fixed = values;
	at(fixed, 0) = 11;	 // CM: the values can change
	Check(storage[0] == 11);

	at(values, 2)++;
	uint32Ref third = &at(values, 2);  // the element itself
	*third += 1;
	Check(storage[2] == 32 && third == storage + 2 && len(values) == 3);
}

static usize asked;
static usize Next(void) { return asked++; }

Test(cframework/memory, BuiltInsWorkOutTheirArgumentsOnce) {
	uint32 storage[3] = {10, 20, 30};
	uint32Array values = NewArrayOf(uint32, storage);
	asked = 0;
	at(values, Next()) = 1;
	Check(asked == 1 && storage[0] == 1);
	uint32Array rest = part(values, Next(), Next() + 1);
	Check(asked == 3 && rest.Data == storage + 1 && len(rest) == 2);

	uint32 indexes[] = {2, 0};
	uint32Array order = NewArrayOf(uint32, indexes);
	Check(at(values, at(order, 0)) == 30);	// one inside another
}

Test(cframework/memory, AtPanicsOutsideTheArray) {
	byte storage[3] = {};
	byteArray bytes = NewArrayOf(byte, storage);
	CheckPanics("index 3 out of range, length 3", at(bytes, 3) = 1);

	byteArray empty = {nil, 0};
	CheckPanics("out of range, length 0", (void)at(empty, empty.Length - 1));	// a wrapped index is caught too
}

Test(cframework/memory, PartIsAViewOfTheSameStorage) {
	byte storage[10] = {0, 1, 2, 3, 4, 5, 6, 7, 8, 9};
	byteArray all = NewArrayOf(byte, storage);
	byteArray middle = part(all, 3, 7);
	Check(middle.Length == 4 && middle.Data == storage + 3);
	Check(at(middle, 0) == 3 && at(middle, 3) == 6);
	at(middle, 0) = 33;
	Check(storage[3] == 33);

	byteArray none = part(all, 10, 10);
	Check(none.Length == 0);
}

Test(cframework/memory, PartsOfReadOnlyArraysAreReadOnly) {
	byte storage[4] = {1, 2, 3, 4};
	byteArray writable = NewArrayOf(byte, storage);
	byteArrayMC fromReadOnly = part(byteArrayView(writable), 0, 2);	 // a writable part does not compile
	byteArray fromWritable = part(writable, 0, 2);
	Check(fromReadOnly.Length == 2 && fromWritable.Length == 2);

	byteList list = {};
	list.Data = storage;
	list.Length = 4;
	byteArray fromList = part(byteListArray(&list), 1, 3);	 // a part of a list is an array
	Check(at(fromList, 0) == 2);
}

Test(cframework/memory, PartPanicsOutsideTheArray) {
	byte storage[4] = {};
	byteArray bytes = NewArrayOf(byte, storage);
	CheckPanics("range 2 to 5 out of range, length 4", (void)part(bytes, 2, 5));
	CheckPanics("range 3 to 1 out of range, length 4", (void)part(bytes, 3, 1));
}

Test(cframework/memory, ArrayViewSeesTheSameValues) {
	int16 storage[2] = {-1, 2};
	int16Array writable = NewArrayOf(int16, storage);
	int16ArrayMC readOnly = int16ArrayView(writable);
	Check(readOnly.Data == storage && readOnly.Length == 2);
	Check(at(readOnly, 0) == -1);
}

Test(cframework/memory, ArrayCopyCopiesWhatFits) {
	byte sourceStorage[5] = {1, 2, 3, 4, 5};
	byte smallStorage[3] = {};
	byte largeStorage[8] = {};
	byteArray source = NewArrayOf(byte, sourceStorage);

	Check(byteArrayCopy(NewArrayOf(byte, smallStorage), byteArrayView(source)) == 3);
	Check(smallStorage[0] == 1 && smallStorage[2] == 3);

	Check(byteArrayCopy(NewArrayOf(byte, largeStorage), byteArrayView(source)) == 5);
	Check(largeStorage[4] == 5 && largeStorage[5] == 0);
}

Test(cframework/memory, ArrayCopyHandlesOverlap) {
	byte storage[6] = {1, 2, 3, 4, 5, 6};
	byteArray all = NewArrayOf(byte, storage);
	Check(byteArrayCopy(part(all, 1, 6), byteArrayView(part(all, 0, 5))) == 5);  // shift right by one
	Check(storage[0] == 1 && storage[1] == 1 && storage[2] == 2 && storage[5] == 5);
}
