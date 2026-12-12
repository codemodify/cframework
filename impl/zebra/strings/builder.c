#include <cframework/strings>

// A builder is a char list plus its own "full" flag, which any failed append sets: out of memory, the Limit, or
// full storage without an allocator. With storage that cannot grow, an append copies what still fits.

StringBuilder cframeworkNewStringBuilder(AllocatorRef allocator, byteArray storage, StringBuilderOptions options, AllocationSiteRefMC site) {
	StringBuilder builder;
	memset(&builder, 0, sizeof(builder));
	ListOptions listOptions = {options.Capacity != 0 ? options.Capacity : 64, options.GrowBy, options.Limit};
	cframeworkListNew(&builder.text, sizeof(builder.text), allocator, storage.Data, storage.Length, sizeof(char), alignof(char),
				   listOptions, site);
	return builder;
}

void cframeworkStringBuilderAppend(StringBuilderRef builder, string text, AllocationSiteRefMC site) {
	Ensure(builder != nil);
	if (builder->full || text.Length == 0) {
		return;
	}
	error err = cframeworkListAppendMany(&builder->text, sizeof(builder->text), (pointer)text.Data, text.Length, sizeof(char), true, nil, site);
	if (err != nil) {
		builder->full = true;
	}
}

bool cframework_strings_Full(StringBuilderRefMC builder) {
	Ensure(builder != nil);
	return builder->full;
}

string cframework_strings_Text(StringBuilderRefMC builder) {
	Ensure(builder != nil);
	return (string){builder->text.Data, builder->text.Length};
}

void cframework_strings_DeleteBuilder(StringBuilderRef builder) {
	if (builder == nil) {
		return;
	}
	charListDelete(&builder->text);
	builder->full = false;
}
