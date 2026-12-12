#include <cframework/strings>

// The `strings` package's own functions: the ones that allocate, so the memory check knows which package call
// made an allocation and where in the program it was called from. The rest of the table points at the block's
// functions directly.

StringBuilder cframework_strings_NewBuilder(AllocatorRef allocator, StringBuilderOptions options) {
	return cframeworkNewStringBuilder(allocator, (byteArray){nil, 0}, options, cframeworkPackageSite("strings.NewBuilder"));
}

StringBuilder cframework_strings_NewBuilderOf(byteArray storage, AllocatorRef allocator, StringBuilderOptions options) {
	return cframeworkNewStringBuilder(allocator, storage, options, cframeworkPackageSite("strings.NewBuilderOf"));
}

void cframework_strings_Append(StringBuilderRef builder, string text) {
	cframeworkStringBuilderAppend(builder, text, cframeworkPackageSite("strings.Append"));
}

void cframework_strings_AppendFormat(StringBuilderRef builder, FormattedText text) {
	cframeworkStringBuilderFormat(builder, text.format, text.values, text.count, text.file, text.line, text.function,
							   cframeworkPackageSite("strings.AppendFormat"));
}

// a builder over the caller's room, which never grows: what does not fit is left out
string cframework_strings_Format(byteArray room, FormattedText text) {
	StringBuilder line = cframeworkNewStringBuilder(nil, room, (StringBuilderOptions){}, nil);
	cframeworkStringBuilderFormat(&line, text.format, text.values, text.count, text.file, text.line, text.function, nil);
	return cframework_strings_Text(&line);
}

// empty text needs no memory: its copy is empty too, so only a copy shorter than the text means out of memory
string cframework_strings_Clone(AllocatorRef allocator, string text) {
	if (text.Length == 0) {
		return (string){};
	}
	char* data = cframeworkAllocate(allocator, text.Length, sizeof(char), alignof(char), cframeworkPackageSite("strings.Clone"));
	if (data == nil) {
		return (string){};
	}
	memcpy(data, text.Data, text.Length);
	return (string){data, text.Length};
}

charArray cframework_strings_NewCString(AllocatorRef allocator, string text) {
	return cframeworkNewCString(allocator, text, cframeworkPackageSite("strings.NewCString"));
}

void cframework_strings_DeleteCString(AllocatorRef allocator, charArrayRef text) {
	cframeworkDeleteCString(allocator, text, cframeworkPackageSite("strings.DeleteCString"));
}
