#include <cframework/memory>

#include <stdckdint.h>  // checked arithmetic: a size that would overflow is caught, not wrapped

// Every list has the layout of `cframeworkList`. Lists are reached only through memcpy, which C allows for any type,
// so the typed list of the caller and the generic one here never alias.

static cframeworkList listLoad(pointer list, usize listSize) {
	Ensure(list != nil);
	Ensure(listSize == sizeof(cframeworkList));
	cframeworkList loaded;
	memcpy(&loaded, list, sizeof(loaded));
	return loaded;
}

static void listStore(pointer list, cframeworkList const* stored) { memcpy(list, stored, sizeof(*stored)); }

void cframeworkListNew(pointer list, usize listSize, AllocatorRef allocator, pointer storage, usize storageLength,
					usize elementSize, usize alignment, ListOptions options, AllocationSiteRefMC site) {
	Ensure(list != nil);
	Ensure(listSize == sizeof(cframeworkList));
	Ensure(storage != nil || allocator != nil);	 // the elements have to live somewhere

	cframeworkList made;
	memset(&made, 0, sizeof(made));
	made.state.allocator = allocator;
	made.state.storage = storage;
	made.state.elementSize = elementSize;
	made.state.alignment = alignment;
	made.state.growBy = options.GrowBy;
	made.state.limit = options.Limit;

	if (storage != nil) {
		made.Data = storage;
		made.Capacity = storageLength;
	} else {
		made.Capacity = options.Capacity != 0 ? options.Capacity : 4;
		if (options.Limit != 0 && made.Capacity > options.Limit) {
			made.Capacity = options.Limit;
		}
		made.Data = cframeworkAllocate(allocator, made.Capacity, elementSize, alignment, site);
		if (made.Data == nil) {
			made.Capacity = 0;	// out of memory now; the first append tries again
		}
	}
	if (options.Limit != 0 && made.Capacity > options.Limit) {
		made.Capacity = options.Limit;
	}
	listStore(list, &made);
}

// room for `more` elements: in place when the allocator can, otherwise allocate, copy, free
static error listMakeRoom(cframeworkList* list, usize more, AllocationSiteRefMC site) {
	if (more <= list->Capacity - list->Length) {
		return nil;
	}
	usize needed;
	if (ckd_add(&needed, list->Length, more)) {
		return errors.OutOfMemory;
	}
	usize limit = list->state.limit;
	AllocatorRef allocator = list->state.allocator;
	if ((limit != 0 && needed > limit) || allocator == nil) {
		list->state.full = true;
		return memory.ErrFull;
	}

	usize size = list->state.elementSize;
	usize grown = list->Capacity;
	while (grown < needed) {
		usize next = 4;
		bool overflowed = list->state.growBy != 0 ? ckd_add(&next, grown, list->state.growBy) : grown >= 2 && ckd_mul(&next, grown, 2);
		if (overflowed) {
			return errors.OutOfMemory;
		}
		grown = next;
	}
	if (limit != 0 && grown > limit) {
		grown = limit;
	}
	usize grownBytes;
	if (ckd_mul(&grownBytes, grown, size)) {
		return errors.OutOfMemory;
	}

	bool ownsData = list->state.storage == nil && list->Data != nil;
	if (ownsData && allocator->Resize(allocator->Context, list->Data, list->Capacity * size, grownBytes, list->state.alignment, site)) {
		memset((byteRef)list->Data + list->Capacity * size, 0, (grown - list->Capacity) * size);
		list->Capacity = grown;
		return nil;
	}

	pointer moved = cframeworkAllocate(allocator, grown, size, list->state.alignment, site);
	if (moved == nil) {
		return errors.OutOfMemory;
	}
	if (list->Length > 0) {
		memcpy(moved, list->Data, list->Length * size);
	}
	if (ownsData) {
		cframeworkFree(allocator, list->Data, list->Capacity, size, list->state.alignment, site);
	}
	list->state.storage = nil;	// from here on the data belongs to the allocator
	list->Data = moved;
	list->Capacity = grown;
	return nil;
}

error cframeworkListAppend(pointer list, usize listSize, pointer value, usize valueSize, AllocationSiteRefMC site) {
	return cframeworkListAppendMany(list, listSize, value, 1, valueSize, false, nil, site);
}

error cframeworkListAppendMany(pointer list, usize listSize, pointer values, usize count, usize valueSize, bool partial,
							usizeRef appended, AllocationSiteRefMC site) {
	cframeworkList loaded = listLoad(list, listSize);
	Ensure(valueSize == loaded.state.elementSize);	// a list made by its type's ListNew or ListOf
	usize taking = count;
	error err = listMakeRoom(&loaded, count, site);
	if (err != nil) {
		taking = 0;
		if (partial) {
			usize room = loaded.Capacity - loaded.Length;
			if (err == memory.ErrFull && loaded.state.allocator != nil && loaded.state.limit > loaded.Capacity &&
				listMakeRoom(&loaded, loaded.state.limit - loaded.Length, site) == nil) {
				room = loaded.Capacity - loaded.Length;	 // grown as far as the limit allows
			}
			taking = room < count ? room : count;
		}
	}
	if (taking > 0) {
		memcpy((byteRef)loaded.Data + loaded.Length * valueSize, values, taking * valueSize);
		loaded.Length += taking;
	}
	if (appended != nil) {
		*appended = taking;
	}
	listStore(list, &loaded);
	return err;
}

void cframeworkListDelete(pointer list, AllocationSiteRefMC site) {
	if (list == nil) {
		return;
	}
	cframeworkList loaded;
	memcpy(&loaded, list, sizeof(loaded));
	if (loaded.state.storage == nil && loaded.Data != nil && loaded.state.allocator != nil) {
		cframeworkFree(loaded.state.allocator, loaded.Data, loaded.Capacity, loaded.state.elementSize, loaded.state.alignment, site);
	}
	memset(list, 0, sizeof(loaded));
}
