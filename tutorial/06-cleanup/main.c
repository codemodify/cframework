//
// Step 6 of 10: cleaning up at every return.
//
// A C function that allocates, then can fail in several places, frees in each of them or jumps to a cleanup label.
// Deferred does it for you: the cleanup runs when the variable goes out of scope, at every return, early ones
// included, like Go's defer. (It is the compiler's cleanup attribute, which GCC and clang both have.)
//
//		Deferred(strings, DeleteBuilder) StringBuilder card = ...;	 // strings.DeleteBuilder(&card) on the way out
//
// The builder here grows from the allocator as text is added, unlike strings.Format's 1 KB, so it has to be given
// back. PrintCard returns early once, and the memory check (step 5) still finds nothing left over.
//
//		brick build && output/linux-amd64-debug/06-cleanup
//

#include <cframework/os>
#include <cframework/runtime>
#include <cframework/strings>

DefineError(errNoName, "the name is empty");

// a card of greetings, built in memory, then printed; every return gives the builder back
static error PrintCard(AllocatorRef allocator, string name, uint32 lines) {
	Deferred(strings, DeleteBuilder) StringBuilder card = strings.NewBuilder(allocator, (StringBuilderOptions){});
	if (len(name) == 0) {
		return errNoName;  // given back here
	}
	for (uint32 i = 1; i <= lines; i++) {
		strings.AppendFormat(&card, "{}. hello, {}\n", FormatUint(i), FormatString(name));
	}
	if (strings.Full(&card)) {
		return errors.OutOfMemory;	// here: a failed append is remembered, so the builder is checked once, at the end
	}
	return os.WriteString(os.Stdout(), strings.Text(&card));  // and here
}

error Main() {
	AllocatorRef allocator = runtime.Allocator();
	error err = PrintCard(allocator, NewStringOf("cframework"), 3);
	if (err != nil) {
		return err;
	}
	err = PrintCard(allocator, NewStringOf(""), 3);
	os.WriteStdout(strings.Format("a card with no name: {}\n", FormatError(err)));
	return nil;
}
