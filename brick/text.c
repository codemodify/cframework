#include "brick.h"

string NextWord(stringRef rest) {
	string text = strings.TrimSpace(*rest);
	usize end = 0;
	while (end < text.Length && text.Data[end] != ' ' && text.Data[end] != '\t') {
		end++;
	}
	*rest = strings.TrimSpace(part(text, end, text.Length));
	return part(text, 0, end);
}

string TextCopy(AllocatorRef allocator, string text) {
	charArray copy = charArrayNew(allocator, text.Length);
	if (copy.Length != text.Length) {
		return (string){nil, 0};
	}
	charArrayCopy(copy, text);
	return (string){copy.Data, copy.Length};
}

// a closed standard output (`brick test | head`) is no reason to stop working
void Say(string text) { os.WriteStdout(text); }

void Complain(string text) { os.WriteStderr(text); }
