// a string is read-only: at reads its bytes, and does not write them
#include <cframework/types>
void Example(string text, charArray letters);
void Example(string text, charArray letters) {
#ifndef cframework_negative_control
	at(text, 0) = 'x';
	(void)letters;
#else
	at(letters, 0) = at(text, 0);
#endif
}
