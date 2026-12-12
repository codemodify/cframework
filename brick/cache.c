#include "brick.h"

// The cache, shared by every project, target and mode on this machine:
//
//		manifests/<2>/<key>			what compiling one file read, and what it made
//		objects/<2>/<hash>.o		objects, named by their contents
//		temporary/					compiler output on its way in
//
// The key is the hash of what decides the object: the toolchain, the target, the mode, the flags, the source's path
// (it is in the object: assertions, debug information) and its contents. A manifest is text, the newest first:
//
//		brick 1
//		object <hash>
//		header <hash> <size> <modified> <volume> <number> <path>
//		...
//		object <hash>				an earlier object, made when the headers were different
//		header ...
//
// Keeping earlier objects means going back to an earlier version of a header (switching branches and back) finds
// the object made then; a manifest keeps the newest few.
//
// A header with the same size, time and identity as recorded is taken as unchanged; any other is hashed again. A
// header written in the two seconds before it was recorded keeps no size and time, since a change in the same
// clock tick would not show (as git's "racily clean" files): it is always hashed. Everything lands in the cache
// by an atomic rename, so brick processes running at once can share it.
//
// These run in compile jobs, on pool threads: they allocate from the shared allocator and give it all back.

enum { pathRoom = 4096, versionsKept = 8 };

static Duration const recentChange = 2 * chrono.Second;

typedef struct {
	byte storage[pathRoom];
	StringBuilder builder;
} PathText;

static void hexOf(Hash hash, char text[64]) {
	static char const digits[] = "0123456789abcdef";
	for (usize i = 0; i < sizeof(hash.Bytes); i++) {
		text[2 * i] = digits[hash.Bytes[i] >> 4];
		text[2 * i + 1] = digits[hash.Bytes[i] & 15];
	}
}

// "<cache>/<area>/<first two of hex>/<hex><suffix>"
static string entryPath(PathText* path, BuildRefMC build, char const* area, Hash hash, char const* suffix, bool folderOnly) {
	char hex[64];
	hexOf(hash, hex);
	path->builder = strings.NewBuilderOf(NewArrayOf(byte, path->storage), nil, (StringBuilderOptions){});
	strings.AppendFormat(&path->builder, "{}/{}/{}", FormatString(build->cache), FormatString((string){area, strlen(area)}),
						FormatString((string){hex, 2}));
	if (!folderOnly) {
		strings.AppendFormat(&path->builder, "/{}{}", FormatString((string){hex, sizeof(hex)}), FormatString((string){suffix, strlen(suffix)}));
	}
	return strings.Full(&path->builder) ? (string){nil, 0} : strings.Text(&path->builder);
}

error CacheFolder(AllocatorRef allocator, stringRef folder) {
	string base;
	string home;
	if (os.LookupEnv(NewStringOf("XDG_CACHE_HOME"), &base) && base.Length > 0) {
		*folder = filepath.Join(allocator, base, NewStringOf("brick"));
	} else if (os.LookupEnv(NewStringOf("HOME"), &home) && home.Length > 0) {
#if defined(cframework_os_darwin)
		*folder = filepath.Join(allocator, home, NewStringOf("Library/Caches/brick"));
#else
		*folder = filepath.Join(allocator, home, NewStringOf(".cache/brick"));
#endif
	} else {
		return errors.NotFound;
	}
	char const* areas[] = {"manifests", "objects", "temporary"};
	for (usize i = 0; i < 3; i++) {
		error err = os.MkdirAll(filepath.Join(allocator, *folder, (string){areas[i], strlen(areas[i])}), (FileOptions){});
		if (err != nil) {
			return err;
		}
	}
	return nil;
}

error CacheKey(BuildRefMC build, string source, CacheEntryRef entry) {
	byteArray contents;
	error err = os.ReadFile(build->shared, source, &contents);
	if (err != nil) {
		return err;
	}
	string const nothing = {"\0", 1};  // between the parts, so no two lists of parts run together the same way
	Hasher hasher = blake3.NewHasher();
	blake3.AddString(&hasher, NewStringOf("brick 1"));
	blake3.Add(&hasher, (byteArrayMC){build->toolchain.Identity.Bytes, sizeof(build->toolchain.Identity.Bytes)});
	blake3.AddString(&hasher, build->target->Name);
	blake3.AddString(&hasher, nothing);
	blake3.AddString(&hasher, BuildModeName(build->mode));
	blake3.AddString(&hasher, nothing);
	for (usize i = 0; i < build->flags.Length; i++) {
		blake3.AddString(&hasher, build->flags.Data[i]);
		blake3.AddString(&hasher, nothing);
	}
	blake3.AddString(&hasher, source);
	blake3.AddString(&hasher, nothing);
	blake3.Add(&hasher, byteArrayView(contents));
	entry->key = blake3.Finish(&hasher);
	byteArrayDelete(build->shared, &contents);
	return nil;
}

static string word(stringRef rest) { return NextWord(rest); }

static bool headerUnchanged(BuildRefMC build, string line) {
	string hash = word(&line);
	uint64 size;
	int64 modified;
	uint64 volume;
	uint64 number;
	if (strconv.ParseUint(word(&line), &size) != nil || strconv.ParseInt(word(&line), &modified) != nil || strconv.ParseUint(word(&line), &volume) != nil ||
		strconv.ParseUint(word(&line), &number) != nil || line.Length == 0) {
		return false;
	}
	FileInfo info;
	if (os.Stat(line, &info) != nil) {
		return false;
	}
	if (modified != 0 && info.Size == size && info.Modified.nanoseconds == modified && info.Identity.Volume == volume &&
		info.Identity.Number == number) {
		return true;
	}
	Hash now;
	if (blake3.OfFile(build->shared, line, &now) != nil) {
		return false;
	}
	char hex[64];
	hexOf(now, hex);
	return strings.Equal(hash, (string){hex, sizeof(hex)});
}

// the next line of `rest`, which then holds what follows it
static string nextLine(stringRef rest) {
	string line;
	strings.Cut(*rest, '\n', &line, rest);
	return line;
}

// sets entry->Object when the object named in the manifest is still in the cache
static bool takeObject(BuildRefMC build, CacheEntryRef entry, string object) {
	if (object.Length != 64) {
		return false;
	}
	PathText objectPath;
	objectPath.builder = strings.NewBuilderOf(NewArrayOf(byte, objectPath.storage), nil, (StringBuilderOptions){});
	strings.AppendFormat(&objectPath.builder, "{}/objects/{}/{}.o", FormatString(build->cache), FormatString(part(object, 0, 2)),
						FormatString(object));
	string path = strings.Text(&objectPath.builder);
	FileInfo info;
	if (strings.Full(&objectPath.builder) || path.Length > sizeof(entry->objectText) || os.Stat(path, &info) != nil) {
		return false;
	}
	memcpy(entry->objectText, path.Data, path.Length);
	entry->Object = (string){entry->objectText, path.Length};
	return true;
}

// the first version whose headers are all as they were
bool CacheFind(BuildRefMC build, CacheEntryRef entry) {
	PathText manifestPath;
	string manifest = entryPath(&manifestPath, build, "manifests", entry->key, "", false);
	byteArray contents;
	if (manifest.Length == 0 || os.ReadFile(build->shared, manifest, &contents) != nil) {
		return false;
	}
	string rest = StringOfBytes(contents);
	string first = nextLine(&rest);
	bool found = false;
	if (strings.Equal(first, NewStringOf("brick 1"))) {
		string object = {nil, 0};
		bool matches = false;
		while (!found && rest.Length > 0) {
			string line = nextLine(&rest);
			string kind = word(&line);
			if (strings.Equal(kind, NewStringOf("object"))) {
				if (matches) {
					found = takeObject(build, entry, object);  // the version before this one held
				}
				object = line;
				matches = true;
			} else if (strings.Equal(kind, NewStringOf("header")) && matches) {
				matches = headerUnchanged(build, line);
			}
		}
		if (!found && matches) {
			found = takeObject(build, entry, object);  // the last version
		}
	}
	byteArrayDelete(build->shared, &contents);
	return found;
}

// the versions after the newest, from the manifest as it was: up to versionsKept - 1 of them
static void keepEarlier(StringBuilderRef manifest, string earlier) {
	string rest = earlier;
	if (!strings.Equal(nextLine(&rest), NewStringOf("brick 1"))) {
		return;
	}
	usize versions = 0;
	while (rest.Length > 0) {
		string line = nextLine(&rest);
		if (strings.HasPrefix(line, NewStringOf("object ")) && ++versions == versionsKept) {
			return;
		}
		strings.AppendFormat(manifest, "{}\n", FormatString(line));
	}
}

// one line for a header the compiler read
static error recordHeader(BuildRefMC build, StringBuilderRef manifest, string path) {
	FileInfo info;
	Hash hash;
	error err = os.Stat(path, &info);
	if (err == nil) {
		err = blake3.OfFile(build->shared, path, &hash);
	}
	if (err != nil) {
		return err;
	}
	if (chrono.WallNow().nanoseconds - info.Modified.nanoseconds < recentChange) {
		info = (FileInfo){};  // too recent to trust its size and time: hashed every time
	}
	char hex[64];
	hexOf(hash, hex);
	strings.AppendFormat(manifest, "header {} {} {} {} {} {}\n", FormatString((string){hex, sizeof(hex)}), FormatUint(info.Size),
						FormatInt(info.Modified.nanoseconds), FormatUint(info.Identity.Volume), FormatUint(info.Identity.Number),
						FormatString(path));
	return nil;
}

// Make's syntax, as gcc and clang write it: "target: dependency dependency \<newline> dependency"; in a name,
// "\ " is a space and "$$" a dollar sign. The first dependency is the source itself.
static error recordHeaders(BuildRefMC build, StringBuilderRef manifest, string dependencies, string source) {
	usize at = 0;
	while (at < dependencies.Length && !(dependencies.Data[at] == ':' && (at + 1 == dependencies.Length || dependencies.Data[at + 1] == ' ' ||
																		   dependencies.Data[at + 1] == '\n'))) {
		at++;
	}
	at++;
	char name[pathRoom];
	usize length = 0;
	for (; at <= dependencies.Length; at++) {
		char c = at < dependencies.Length ? dependencies.Data[at] : '\n';
		char next = at + 1 < dependencies.Length ? dependencies.Data[at + 1] : 0;
		bool between = c == ' ' || c == '\n' || c == '\r' || c == '\t';
		if (c == '\\' && (next == '\n' || next == '\r')) {
			between = true;	 // a line continued
			at++;
		} else if ((c == '\\' && next == ' ') || (c == '$' && next == '$')) {
			c = next;  // an escaped space or dollar sign, part of the name
			at++;
		}
		if (!between) {
			if (length == sizeof(name)) {
				return os.ErrNameTooLong;
			}
			name[length++] = c;
			continue;
		}
		if (length > 0) {
			string path = {name, length};
			error err = strings.Equal(path, source) ? nil : recordHeader(build, manifest, path);
			if (err != nil) {
				return err;
			}
		}
		length = 0;
	}
	return nil;
}

error CacheStore(BuildRefMC build, CacheEntryRef entry, string object, string dependencies, string source) {
	Hash contents;
	error err = blake3.OfFile(build->shared, object, &contents);
	PathText folder;
	PathText kept;
	if (err == nil) {
		err = os.MkdirAll(entryPath(&folder, build, "objects", contents, "", true), (FileOptions){});
	}
	string target = entryPath(&kept, build, "objects", contents, ".o", false);
	if (err == nil && target.Length == 0) {
		err = os.ErrNameTooLong;
	}
	if (err == nil) {
		err = os.Rename(object, target);
	}
	byteArray depended = {nil, 0};
	if (err == nil) {
		err = os.ReadFile(build->shared, dependencies, &depended);
	}
	StringBuilder manifest = strings.NewBuilder(build->shared, (StringBuilderOptions){});
	if (err == nil) {
		char hex[64];
		hexOf(contents, hex);
		strings.AppendFormat(&manifest, "brick 1\nobject {}\n", FormatString((string){hex, sizeof(hex)}));
		err = recordHeaders(build, &manifest, StringOfBytes(depended), source);
	}
	if (err == nil && strings.Full(&manifest)) {
		err = errors.OutOfMemory;
	}
	PathText manifestFolder;
	PathText manifestPath;
	string manifestName = entryPath(&manifestPath, build, "manifests", entry->key, "", false);
	if (err == nil) {
		err = os.MkdirAll(entryPath(&manifestFolder, build, "manifests", entry->key, "", true), (FileOptions){});
	}
	byteArray earlier = {nil, 0};
	if (err == nil && os.ReadFile(build->shared, manifestName, &earlier) == nil) {
		keepEarlier(&manifest, StringOfBytes(earlier));
	}
	byteArrayDelete(build->shared, &earlier);
	if (err == nil && strings.Full(&manifest)) {
		err = errors.OutOfMemory;
	}
	if (err == nil) {
		err = os.WriteFileString(manifestName, strings.Text(&manifest), (FileOptions){});
	}
	if (err == nil) {
		memcpy(entry->objectText, target.Data, target.Length);
		entry->Object = (string){entry->objectText, target.Length};
	}
	strings.DeleteBuilder(&manifest);
	byteArrayDelete(build->shared, &depended);
	(void)!os.Remove(dependencies);
	return err;
}
