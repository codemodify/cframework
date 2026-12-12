#ifndef cframework_hash_blake3_h
#define cframework_hash_blake3_h

//
// cframework/hash/blake3: content hashing, for the build cache.
// design.md section 12 ("Hash"); under-the-hood.md section 11.
//
//		Hasher hasher = blake3.NewHasher();			// a plain value, no allocator
//		blake3.AddString(&hasher, flags);			// text; blake3.Add takes bytes
//		blake3.AddString(&hasher, source);
//		Hash key = blake3.Finish(&hasher);
//
//		strings.AppendFormat(&name, "cache/{}", FormatHash(key));		// 64 hex digits
//
// BLAKE3, 256 bits: cryptographic, so a cache shared between machines cannot be fed crafted collisions, and the
// same on every CPU and byte order.
//

#include <cframework/strings>
#include <cframework/types>

typedef struct {
	byte Bytes[32];
} Hash;
DefineRef(Hash);

// what is being hashed; about 1.9 KB, on the stack
typedef struct {
	uint32 chunkValue[8];  // the chaining value of the chunk being filled
	uint64 chunkCounter;
	byte block[64];
	uint8 blockLength;
	uint8 blocksCompressed;
	uint8 stackLength;
	uint32 stack[54][8];  // chaining values of finished subtrees: enough for 2^64 bytes
} Hasher;
DefineRef(Hasher);

Hasher cframework_blake3_NewHasher(void);

void cframework_blake3_Add(HasherRef hasher, byteArrayMC data);
static inline void cframework_blake3_AddString(HasherRef hasher, string text) { cframework_blake3_Add(hasher, BytesOfString(text)); }

// the hash of everything added so far; more may still be added afterwards
Hash cframework_blake3_Finish(HasherRefMC hasher);

// the hash of bytes or text, in one call
Hash cframework_blake3_Of(byteArrayMC data);
static inline Hash cframework_blake3_OfString(string text) { return cframework_blake3_Of(BytesOfString(text)); }

// the hash of a file's contents, read in pieces: a file of any size takes 16 KB of stack and, from the allocator,
// only the open file's record
[[nodiscard]] error cframework_blake3_OfFile(AllocatorRef allocator, string path, HashRef hash);

static inline bool cframework_blake3_Equal(Hash a, Hash b) { return memcmp(a.Bytes, b.Bytes, sizeof(a.Bytes)) == 0; }

// 64 lowercase hex digits
void cframeworkFormatHashWrite(StringBuilderRef builder, FormatValueRefMC value, AllocationSiteRefMC site);

// the one-element array holds a copy of the hash until the formatting call it is part of has finished
#define FormatHash(hash) cframeworkFormatWith(cframeworkFormatHashWrite, 0, (Hash[]){(hash)})

// ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~
// The package: cframework_blake3_<Name> above is called or read as blake3.<Name>. The table is constant, so an
// optimised build calls the functions directly and folds the constants.

typedef struct {
	typeof(cframework_blake3_NewHasher)* NewHasher;
	typeof(cframework_blake3_Add)* Add;
	typeof(cframework_blake3_AddString)* AddString;
	typeof(cframework_blake3_Finish)* Finish;
	typeof(cframework_blake3_Of)* Of;
	typeof(cframework_blake3_OfString)* OfString;
	typeof(cframework_blake3_OfFile)* OfFile cframeworkMustUse;
	typeof(cframework_blake3_Equal)* Equal;
} cframeworkBlake3Package;

[[maybe_unused]] static cframeworkBlake3Package const blake3 = {
	.NewHasher = cframework_blake3_NewHasher,
	.Add = cframework_blake3_Add,
	.AddString = cframework_blake3_AddString,
	.Finish = cframework_blake3_Finish,
	.Of = cframework_blake3_Of,
	.OfString = cframework_blake3_OfString,
	.OfFile = cframework_blake3_OfFile,
	.Equal = cframework_blake3_Equal,
};

#endif
