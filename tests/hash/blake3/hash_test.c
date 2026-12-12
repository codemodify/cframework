#include <cframework/testing>

#include <cframework/hash/blake3>
#include <cframework/memory>
#include <cframework/os>
#include <cframework/strings>

#include <stdio.h>

// BLAKE3's official test inputs: byte i is i % 251. The expected hashes come from zig's standard library, an
// implementation of its own; those for 0 and 1 bytes are also the first two of the official vectors.
typedef struct {
	usize length;
	char const* hash;
} Vector;

static Vector const vectors[] = {
	{0, "af1349b9f5f9a1a6a0404dea36dcc9499bcb25c9adc112b7cc9a93cae41f3262"},
	{1, "2d3adedff11b61f14c886e35afa036736dcd87a74d27b5c1510225d0f592e213"},
	{2, "7b7015bb92cf0b318037702a6cdd81dee41224f734684c2c122cd6359cb1ee63"},
	{3, "e1be4d7a8ab5560aa4199eea339849ba8e293d55ca0a81006726d184519e647f"},
	{63, "e9bc37a594daad83be9470df7f7b3798297c3d834ce80ba85d6e207627b7db7b"},
	{64, "4eed7141ea4a5cd4b788606bd23f46e212af9cacebacdc7d1f4c6dc7f2511b98"},
	{65, "de1e5fa0be70df6d2be8fffd0e99ceaa8eb6e8c93a63f2d8d1c30ecb6b263dee"},
	{127, "d81293fda863f008c09e92fc382a81f5a0b4a1251cba1634016a0f86a6bd640d"},
	{128, "f17e570564b26578c33bb7f44643f539624b05df1a76c81f30acd548c44b45ef"},
	{129, "683aaae9f3c5ba37eaaf072aed0f9e30bac0865137bae68b1fde4ca2aebdcb12"},
	{1023, "10108970eeda3eb932baac1428c7a2163b0e924c9a9e25b35bba72b28f70bd11"},
	{1024, "42214739f095a406f3fc83deb889744ac00df831c10daa55189b5d121c855af7"},
	{1025, "d00278ae47eb27b34faecf67b4fe263f82d5412916c1ffd97c8cb7fb814b8444"},
	{2048, "e776b6028c7cd22a4d0ba182a8bf62205d2ef576467e838ed6f2529b85fba24a"},
	{2049, "5f4d72f40d7a5f82b15ca2b2e44b1de3c2ef86c426c95c1af0b6879522563030"},
	{3072, "b98cb0ff3623be03326b373de6b9095218513e64f1ee2edd2525c7ad1e5cffd2"},
	{3073, "7124b49501012f81cc7f11ca069ec9226cecb8a2c850cfe644e327d22d3e1cd3"},
	{4096, "015094013f57a5277b59d8475c0501042c0b642e531b0a1c8f58d2163229e969"},
	{4097, "9b4052b38f1c5fc8b1f9ff7ac7b27cd242487b3d890d15c96a1c25b8aa0fb995"},
	{5120, "9cadc15fed8b5d854562b26a9536d9707cadeda9b143978f319ab34230535833"},
	{5121, "628bd2cb2004694adaab7bbd778a25df25c47b9d4155a55f8fbd79f2fe154cff"},
	{6144, "3e2e5b74e048f3add6d21faab3f83aa44d3b2278afb83b80b3c35164ebeca205"},
	{6145, "f1323a8631446cc50536a9f705ee5cb619424d46887f3c376c695b70e0f0507f"},
	{7168, "61da957ec2499a95d6b8023e2b0e604ec7f6b50e80a9678b89d2628e99ada77a"},
	{7169, "a003fc7a51754a9b3c7fae0367ab3d782dccf28855a03d435f8cfe74605e7817"},
	{8192, "aae792484c8efe4f19e2ca7d371d8c467ffb10748d8a5a1ae579948f718a2a63"},
	{8193, "bab6c09cb8ce8cf459261398d2e7aef35700bf488116ceb94a36d0f5f1b7bc3b"},
	{16384, "f875d6646de28985646f34ee13be9a576fd515f76b5b0a26bb324735041ddde4"},
	{31744, "62b6960e1a44bcc1eb1a611a8d6235b6b4b78f32e7abc4fb4c6cdcce94895c47"},
	{102400, "bc3e3d41a1146b069abffad3c0d44860cf664390afce4d9661f7902e7943e085"},
};

enum { largestInput = 102400 };

static byte input[largestInput];

static void FillInput(void) {
	for (usize i = 0; i < largestInput; i++) {
		input[i] = (byte)(i % 251);
	}
}

static bool Writes(Hash hash, char const* expected) {
	byte storage[80];
	StringBuilder builder = strings.NewBuilderOf(NewArrayOf(byte, storage), nil, (StringBuilderOptions){});
	strings.AppendFormat(&builder, "{}", FormatHash(hash));
	return strings.Equal(strings.Text(&builder), (string){expected, strlen(expected)});
}

Test(cframework/hash/blake3, HashesMatchTheTestVectors) {
	FillInput();
	usize wrong = 0;
	for (usize i = 0; i < sizeof(vectors) / sizeof(vectors[0]); i++) {
		Hash hash = blake3.Of((byteArrayMC){input, vectors[i].length});
		if (!Writes(hash, vectors[i].hash)) {
			printf("    length %zu: wrong hash\n", vectors[i].length);
			wrong++;
		}
	}
	Check(wrong == 0);
	Check(Writes(blake3.OfString(NewStringOf("abc")), "6437b3ac38465133ffb63b75273a8db548c558465d79db03fd359c6cd5bd9d85"));
}

Test(cframework/hash/blake3, PiecesOfAnySizeGiveTheSameHash) {
	FillInput();
	usize const sizes[] = {1, 7, 63, 64, 65, 1000, 1023, 1024, 1025, 4096, 9999};
	Hash whole = blake3.Of((byteArrayMC){input, largestInput});
	usize wrong = 0;
	for (usize s = 0; s < sizeof(sizes) / sizeof(sizes[0]); s++) {
		Hasher hasher = blake3.NewHasher();
		for (usize at = 0; at < largestInput; at += sizes[s]) {
			usize length = largestInput - at < sizes[s] ? largestInput - at : sizes[s];
			blake3.Add(&hasher, (byteArrayMC){input + at, length});
		}
		wrong += !blake3.Equal(blake3.Finish(&hasher), whole);
	}
	Check(wrong == 0);
}

Test(cframework/hash/blake3, FinishingDoesNotEndTheHasher) {
	Hasher hasher = blake3.NewHasher();
	blake3.AddString(&hasher, NewStringOf("ab"));
	Hash early = blake3.Finish(&hasher);
	Check(blake3.Equal(early, blake3.Finish(&hasher)));	 // the same again
	Check(blake3.Equal(early, blake3.OfString(NewStringOf("ab"))));
	blake3.AddString(&hasher, NewStringOf("c"));
	Check(blake3.Equal(blake3.Finish(&hasher), blake3.OfString(NewStringOf("abc"))));
	Check(!blake3.Equal(early, blake3.Finish(&hasher)));
}

Test(cframework/hash/blake3, TextAndBytesHashAlike) {
	byte bytes[] = {'a', 'b', 'c'};
	Check(blake3.Equal(blake3.Of(byteArrayView(NewArrayOf(byte, bytes))), blake3.OfString(NewStringOf("abc"))));
	Hasher nothing = blake3.NewHasher();
	Check(Writes(blake3.Finish(&nothing), "af1349b9f5f9a1a6a0404dea36dcc9499bcb25c9adc112b7cc9a93cae41f3262"));
}

Test(cframework/hash/blake3, FilesHashAsTheirContents) {
	FillInput();
	string base = testing.TempDir();
	char folder[512];
	snprintf(folder, sizeof(folder), "%.*s/hash", (int)base.Length, base.Data);
	Check(os.MkdirAll((string){folder, strlen(folder)}, (FileOptions){}) == nil);
	char file[600];
	snprintf(file, sizeof(file), "%s/input", folder);
	string name = {file, strlen(file)};
	byteArray big = byteArrayNew(memory.System(), 3 * largestInput + 5);
	for (usize i = 0; i < big.Length; i++) {
		big.Data[i] = input[i % largestInput];
	}
	Check(os.WriteFile(name, byteArrayView(big), (FileOptions){}) == nil);
	MemoryCheckRef check = memory.NewCheck(memory.System());
	Hash hash;
	Check(blake3.OfFile(memory.CheckAllocator(check), name, &hash) == nil);
	Check(blake3.Equal(hash, blake3.Of(byteArrayView(big))));
	Check(blake3.OfFile(memory.CheckAllocator(check), (string){folder, strlen(folder)}, &hash) == os.ErrIsADir);
	snprintf(file, sizeof(file), "%s/missing", folder);
	Check(blake3.OfFile(memory.CheckAllocator(check), (string){file, strlen(file)}, &hash) == errors.NotFound);
	Check(memory.CheckReport(check) == 0);
	memory.DeleteCheck(&check);
	byteArrayDelete(memory.System(), &big);
	Check(os.RemoveAll((string){folder, strlen(folder)}) == nil);
}
