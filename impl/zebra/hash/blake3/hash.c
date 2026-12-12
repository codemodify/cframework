#include <cframework/hash/blake3>
#include <cframework/os>

// BLAKE3, as its specification and public-domain reference implementation describe it, in portable C: bytes are
// read and written little-endian one at a time, so every CPU and byte order gives the same hash. Only the plain
// hash: no keyed mode, no key derivation, 32 bytes of output.
//
// Input is cut into 1 KB chunks, each compressed 64 bytes at a time into a chaining value; chunks are the leaves
// of a binary tree whose parents combine two chaining values. The stack holds the roots of finished subtrees.
// A block is compressed only once more input arrives, so the last one can carry the "end" (and "root") flags.

enum {
	blockSize = 64,
	chunkSize = 1024,
	flagChunkStart = 1 << 0,
	flagChunkEnd = 1 << 1,
	flagParent = 1 << 2,
	flagRoot = 1 << 3,
	fileReadSize = 16 * 1024,
};

static uint32 const initialValue[8] = {0x6A09E667, 0xBB67AE85, 0x3C6EF372, 0xA54FF53A,
									   0x510E527F, 0x9B05688C, 0x1F83D9AB, 0x5BE0CD19};

// which message word each round takes where: the specification's permutation applied once more each round, written
// out so no round moves the words around
static uint8 const schedule[7][16] = {
	{0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15},
	{2, 6, 3, 10, 7, 0, 4, 13, 1, 11, 12, 5, 9, 14, 15, 8},
	{3, 4, 10, 12, 13, 2, 7, 14, 6, 5, 9, 0, 11, 15, 8, 1},
	{10, 7, 12, 9, 14, 3, 13, 15, 4, 0, 11, 2, 5, 8, 1, 6},
	{12, 13, 9, 11, 15, 10, 14, 8, 7, 2, 5, 3, 0, 1, 6, 4},
	{9, 14, 11, 5, 8, 12, 15, 1, 13, 3, 0, 10, 2, 6, 4, 7},
	{11, 15, 5, 0, 1, 9, 8, 6, 14, 10, 2, 12, 3, 4, 7, 13},
};

static uint32 rotateRight(uint32 word, int bits) { return (word >> bits) | (word << (32 - bits)); }

static uint32 loadWord(byte const* bytes) {
	return (uint32)bytes[0] | (uint32)bytes[1] << 8 | (uint32)bytes[2] << 16 | (uint32)bytes[3] << 24;
}

static void storeWord(byte* bytes, uint32 word) {
	bytes[0] = (byte)word;
	bytes[1] = (byte)(word >> 8);
	bytes[2] = (byte)(word >> 16);
	bytes[3] = (byte)(word >> 24);
}

static void wordsOf(byte const block[blockSize], uint32 words[16]) {
	for (int32 i = 0; i < 16; i++) {
		words[i] = loadWord(block + 4 * i);
	}
}

// always inlined, with the rounds written out below: every index is then a constant, and the state and message
// stay in registers; a loop over the rounds is half as fast at -O2
#define hashInline static inline __attribute__((always_inline))

hashInline void mix(uint32 state[16], int a, int b, int c, int d, uint32 x, uint32 y) {
	state[a] = state[a] + state[b] + x;
	state[d] = rotateRight(state[d] ^ state[a], 16);
	state[c] = state[c] + state[d];
	state[b] = rotateRight(state[b] ^ state[c], 12);
	state[a] = state[a] + state[b] + y;
	state[d] = rotateRight(state[d] ^ state[a], 8);
	state[c] = state[c] + state[d];
	state[b] = rotateRight(state[b] ^ state[c], 7);
}

hashInline void compressRound(uint32 state[16], uint32 const m[16], uint8 const s[16]) {
	mix(state, 0, 4, 8, 12, m[s[0]], m[s[1]]);	// the columns
	mix(state, 1, 5, 9, 13, m[s[2]], m[s[3]]);
	mix(state, 2, 6, 10, 14, m[s[4]], m[s[5]]);
	mix(state, 3, 7, 11, 15, m[s[6]], m[s[7]]);
	mix(state, 0, 5, 10, 15, m[s[8]], m[s[9]]);	 // the diagonals
	mix(state, 1, 6, 11, 12, m[s[10]], m[s[11]]);
	mix(state, 2, 7, 8, 13, m[s[12]], m[s[13]]);
	mix(state, 3, 4, 9, 14, m[s[14]], m[s[15]]);
}

// the compression function: seven rounds over a 64-byte block
static void compress(uint32 const value[8], uint32 const m[16], uint64 counter, uint32 length, uint32 flags, uint32 out[16]) {
	uint32 state[16] = {value[0],	   value[1],	  value[2],		 value[3],		  value[4],		  value[5],
						value[6],	   value[7],	  initialValue[0], initialValue[1], initialValue[2], initialValue[3],
						(uint32)counter, (uint32)(counter >> 32), length,	 flags};
	compressRound(state, m, schedule[0]);
	compressRound(state, m, schedule[1]);
	compressRound(state, m, schedule[2]);
	compressRound(state, m, schedule[3]);
	compressRound(state, m, schedule[4]);
	compressRound(state, m, schedule[5]);
	compressRound(state, m, schedule[6]);
	for (int32 i = 0; i < 8; i++) {
		out[i] = state[i] ^ state[i + 8];
		out[i + 8] = state[i + 8] ^ value[i];
	}
}

// a node not yet compressed: the last block of a chunk, or a parent
typedef struct {
	uint32 value[8];
	uint32 block[16];
	uint64 counter;
	uint32 length;
	uint32 flags;
} Node;

static void nodeValue(Node const* node, uint32 value[8]) {
	uint32 out[16];
	compress(node->value, node->block, node->counter, node->length, node->flags, out);
	memcpy(value, out, 8 * sizeof(uint32));
}

static Node parentNode(uint32 const left[8], uint32 const right[8]) {
	Node node = {{}, {}, 0, blockSize, flagParent};
	memcpy(node.value, initialValue, sizeof(node.value));
	memcpy(node.block, left, 8 * sizeof(uint32));
	memcpy(node.block + 8, right, 8 * sizeof(uint32));
	return node;
}

// ~~~~ the chunk being filled

static usize chunkLength(HasherRefMC hasher) { return (usize)hasher->blocksCompressed * blockSize + hasher->blockLength; }

static uint32 chunkStart(HasherRefMC hasher) { return hasher->blocksCompressed == 0 ? flagChunkStart : 0; }

static void chunkNew(HasherRef hasher, uint64 counter) {
	memcpy(hasher->chunkValue, initialValue, sizeof(hasher->chunkValue));
	hasher->chunkCounter = counter;
	memset(hasher->block, 0, sizeof(hasher->block));
	hasher->blockLength = 0;
	hasher->blocksCompressed = 0;
}

// a block that is not the chunk's last
static void chunkCompress(HasherRef hasher, byte const* block) {
	uint32 words[16];
	uint32 out[16];
	wordsOf(block, words);
	compress(hasher->chunkValue, words, hasher->chunkCounter, blockSize, chunkStart(hasher), out);
	memcpy(hasher->chunkValue, out, sizeof(hasher->chunkValue));
	hasher->blocksCompressed++;
}

// `length` fits in the current chunk
static void chunkAdd(HasherRef hasher, byte const* data, usize length) {
	while (length > 0) {
		if (hasher->blockLength == blockSize) {	 // full, and more is coming: it is not the chunk's last
			chunkCompress(hasher, hasher->block);
			memset(hasher->block, 0, sizeof(hasher->block));
			hasher->blockLength = 0;
		}
		if (hasher->blockLength == 0 && length > blockSize) {  // a whole block with more after it: no copy
			chunkCompress(hasher, data);
			data += blockSize;
			length -= blockSize;
			continue;
		}
		usize room = blockSize - (usize)hasher->blockLength;
		usize taken = length < room ? length : room;
		memcpy(hasher->block + hasher->blockLength, data, taken);
		hasher->blockLength = (uint8)(hasher->blockLength + taken);
		data += taken;
		length -= taken;
	}
}

static Node chunkNode(HasherRefMC hasher) {
	Node node = {{}, {}, hasher->chunkCounter, hasher->blockLength, chunkStart(hasher) | flagChunkEnd};
	memcpy(node.value, hasher->chunkValue, sizeof(node.value));
	wordsOf(hasher->block, node.block);
	return node;
}

// ~~~~ the tree

// A finished chunk may complete subtrees: as many as the trailing zero bits of the number of chunks so far. Each
// completed subtree's left half is on the stack, its right half is the new value; they combine into the new value.
static void treeAdd(HasherRef hasher, uint32 value[8], uint64 chunks) {
	while ((chunks & 1) == 0) {
		hasher->stackLength--;
		Node parent = parentNode(hasher->stack[hasher->stackLength], value);
		nodeValue(&parent, value);
		chunks >>= 1;
	}
	memcpy(hasher->stack[hasher->stackLength], value, 8 * sizeof(uint32));
	hasher->stackLength++;
}

Hasher cframework_blake3_NewHasher(void) {
	Hasher hasher;
	memset(&hasher, 0, sizeof(hasher));
	chunkNew(&hasher, 0);
	return hasher;
}

void cframework_blake3_Add(HasherRef hasher, byteArrayMC data) {
	Ensure(hasher != nil);
	byte const* bytes = data.Data;
	usize length = data.Length;
	while (length > 0) {
		if (chunkLength(hasher) == chunkSize) {	 // finished, and more is coming: not the root
			uint32 value[8];
			Node node = chunkNode(hasher);
			nodeValue(&node, value);
			uint64 chunks = hasher->chunkCounter + 1;
			treeAdd(hasher, value, chunks);
			chunkNew(hasher, chunks);
		}
		usize room = chunkSize - chunkLength(hasher);
		usize taken = length < room ? length : room;
		chunkAdd(hasher, bytes, taken);
		bytes += taken;
		length -= taken;
	}
}

// the right edge of the tree, from the current chunk up to the root, which is compressed with the root flag
Hash cframework_blake3_Finish(HasherRefMC hasher) {
	Ensure(hasher != nil);
	Node node = chunkNode(hasher);
	for (usize left = hasher->stackLength; left > 0; left--) {
		uint32 value[8];
		nodeValue(&node, value);
		node = parentNode(hasher->stack[left - 1], value);
	}
	uint32 out[16];
	compress(node.value, node.block, node.counter, node.length, node.flags | flagRoot, out);
	Hash hash;
	for (int32 i = 0; i < 8; i++) {
		storeWord(hash.Bytes + 4 * i, out[i]);
	}
	return hash;
}

Hash cframework_blake3_Of(byteArrayMC data) {
	Hasher hasher = blake3.NewHasher();
	blake3.Add(&hasher, data);
	return blake3.Finish(&hasher);
}

error cframework_blake3_OfFile(AllocatorRef allocator, string path, HashRef hash) {
	Ensure(hash != nil);
	memset(hash, 0, sizeof(*hash));
	FileRef file;
	error err = os.Open(allocator, &file, path, os.ForReading, (FileOptions){});
	if (err != nil) {
		return err;
	}
	Hasher hasher = blake3.NewHasher();
	byte piece[fileReadSize];
	usize count;
	while ((err = os.Read(file, NewArrayOf(byte, piece), &count)) == nil && count > 0) {
		blake3.Add(&hasher, (byteArrayMC){piece, count});
	}
	os.Close(&file);
	if (err == nil) {
		*hash = blake3.Finish(&hasher);
	}
	return err;
}

void cframeworkFormatHashWrite(StringBuilderRef builder, FormatValueRefMC value, AllocationSiteRefMC site) {
	HashRefMC hash = value->value.reference;
	static char const digits[] = "0123456789abcdef";
	char text[2 * sizeof(hash->Bytes)];
	for (usize i = 0; i < sizeof(hash->Bytes); i++) {
		text[2 * i] = digits[hash->Bytes[i] >> 4];
		text[2 * i + 1] = digits[hash->Bytes[i] & 15];
	}
	cframeworkStringBuilderAppend(builder, (string){text, sizeof(text)}, site);
}
