//
// hash: BLAKE3 of text, of bytes, in pieces, and of a whole file; the same on every CPU.
//
//		brick build && output/linux-amd64-debug/hash
//

#include <cframework/hash/blake3>
#include <cframework/os>
#include <cframework/runtime>
#include <cframework/strings>

error Main() {
	AllocatorRef allocator = runtime.Allocator();
	auto text = NewStringOf("hello, world\n");
	Hash whole = blake3.OfString(text);
	os.WriteStdout(strings.Format("{}\n", FormatHash(whole)));

	// in pieces, as the text arrives: a Hasher is a plain value, on the stack
	Hasher hasher = blake3.NewHasher();
	blake3.AddString(&hasher, NewStringOf("hello, "));
	blake3.AddString(&hasher, NewStringOf("world\n"));
	os.WriteStdout(strings.Format("in pieces, the same: {}\n", FormatBool(blake3.Equal(blake3.Finish(&hasher), whole))));

	// bytes, and a file read in pieces however large
	byte data[] = {1, 2, 3, 4};
	os.WriteStdout(strings.Format("four bytes: {}\n", FormatHash(blake3.Of(byteArrayView(NewArrayOf(byte, data))))));
	auto path = NewStringOf("hash-sample.txt");
	Hash ofFile = {};
	error err = os.WriteFileString(path, text, (FileOptions){});
	err = err != nil ? err : blake3.OfFile(allocator, path, &ofFile);
	if (err == nil) {
		os.WriteStdout(strings.Format("the file's, the same: {}\n", FormatBool(blake3.Equal(ofFile, whole))));
	}
	error removed = os.Remove(path);
	return err != nil ? err : removed;
}
