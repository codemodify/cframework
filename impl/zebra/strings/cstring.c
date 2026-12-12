#include <cframework/strings>

// Length + 1 bytes: the text, then \0. Even empty text gets its one byte, so Data is nil only when out of memory.

charArray cframeworkNewCString(AllocatorRef allocator, string text, AllocationSiteRefMC site) {
	if (text.Length == usizeMax) {
		return (charArray){nil, 0};
	}
	char* data = cframeworkAllocate(allocator, text.Length + 1, sizeof(char), alignof(char), site);
	if (data == nil) {
		return (charArray){nil, 0};
	}
	if (text.Length > 0) {
		memcpy(data, text.Data, text.Length);
	}
	data[text.Length] = 0;	// zeroed memory already, but the point of the copy is this byte
	return (charArray){data, text.Length};
}

void cframeworkDeleteCString(AllocatorRef allocator, charArrayRef text, AllocationSiteRefMC site) {
	Ensure(text != nil);
	if (text->Data != nil) {
		cframeworkFree(allocator, text->Data, text->Length + 1, sizeof(char), alignof(char), site);
	}
	*text = (charArray){nil, 0};
}
