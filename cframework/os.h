#ifndef cframework_os_h
#define cframework_os_h

//
// cframework/os: files and folders, the command line and the environment, as Go's os.
// design.md section 12 ("Filesystem"); under-the-hood.md section 9.
//
//		byteArray contents;
//		error err = os.ReadFile(allocator, NewStringOf("/etc/gatewayd.conf"), &contents);
//		if (err == errors.NotFound) { ... }
//		string text = StringOfBytes(contents);
//		...
//		byteArrayDelete(allocator, &contents);
//
//		err = os.WriteFileString(path, text, (FileOptions){.Permissions = os.PermissionsPrivate});	// replaces atomically
//
// Paths are strings with `/` on every OS, in UTF-8, at most 4 KB long. Nothing here changes the current folder:
// it belongs to the whole process, and threads would race on it.
//

#include <cframework/chrono>
#include <cframework/memory>
#include <cframework/runtime>
#include <cframework/types>

cframeworkDeclarePackageError(os, ErrNotADir);	  // a part of the path is not a folder
cframeworkDeclarePackageError(os, ErrIsADir);		  // a folder where a file was expected
cframeworkDeclarePackageError(os, ErrDirNotEmpty);  // a folder to remove still holds something
cframeworkDeclarePackageError(os, ErrNameTooLong);	  // the path is longer than 4 KB, or a part of it longer than the OS allows

// ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~
// What new files and folders get. Windows has no such bits and ignores them.

typedef enum : uint8 {
	cframework_os_PermissionsDefault,	// files 0644, folders 0755, less what the umask takes away
	cframework_os_PermissionsPrivate,	// files 0600, folders 0700: only the owner; for keys and credentials
	cframework_os_PermissionsExecutable,	// 0755
} FilePermissions;

typedef struct {
	FilePermissions Permissions;
} FileOptions;	// the zero value means all defaults

// ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~
// Whole files: the common case

// the file's bytes, from the allocator; an empty file gives an empty array. Free with byteArrayDelete.
[[nodiscard]] error cframework_os_ReadFile(AllocatorRef allocator, string path, byteArrayRef contents);

// writes a new file next to `path`, then renames it over `path`: other programs see the old contents or the new,
// never a part. Not flushed to the disk: a power cut may lose it, never half of it.
[[nodiscard]] error cframework_os_WriteFile(string path, byteArrayMC contents, FileOptions options);
[[nodiscard]] static inline error cframework_os_WriteFileString(string path, string text, FileOptions options) {
	return cframework_os_WriteFile(path, BytesOfString(text), options);
}

// ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~
// Open files: logs, large files, reading in pieces. Unbuffered: every call is one or more calls to the OS.

typedef enum : uint8 {
	cframework_os_ForReading,
	cframework_os_ForWriting,		// creates it, or empties it
	cframework_os_ForAppending,	// creates it if it is missing; every write goes at the end
	cframework_os_ForWritingNew,	// creates it; errors.AlreadyExists if it is there
} FileOpen;

typedef struct File File;  // contents private to the implementation
DefineRef(File);

// on success `file` is set; on an error it is nil
[[nodiscard]] error cframework_os_Open(AllocatorRef allocator, FileRefRef file, string path, FileOpen how, FileOptions options);

// closes it, frees it, sets the reference to nil; usable with Deferred
void cframework_os_Close(FileRefRef file);

// reads what is there, up to the length of `into`; `count` 0 means the end of the file
[[nodiscard]] error cframework_os_Read(FileRef file, byteArray into, usizeRef count);

// writes all of it, or returns an error
[[nodiscard]] error cframework_os_Write(FileRef file, byteArrayMC data);
[[nodiscard]] static inline error cframework_os_WriteString(FileRef file, string text) { return cframework_os_Write(file, BytesOfString(text)); }

// waits until what was written is on the disk
[[nodiscard]] error cframework_os_Sync(FileRef file);

// the process's standard input, output and error, as open files for os.Read and os.Write; from any thread, never
// deleted. Unbuffered: build the text first, then write it in one call.
FileRef cframework_os_Stdin(void);
FileRef cframework_os_Stdout(void);
FileRef cframework_os_Stderr(void);

// what os.WriteStdout and os.WriteStderr return: an error, under a type without the must-use mark
typedef ErrorRecord const* cframeworkErrorToIgnore;

// the text as it is, to standard output or standard error, in one write:
//
//		os.WriteStdout(strings.Format("listening on {}\n", FormatUint(port)));
//
// Theirs are the only errors a program may ignore, as Go programs ignore fmt.Println's; `err = os.WriteStdout(...)`
// still keeps it.
static inline cframeworkErrorToIgnore cframework_os_WriteStdout(string text) { return cframework_os_WriteString(cframework_os_Stdout(), text); }
static inline cframeworkErrorToIgnore cframework_os_WriteStderr(string text) { return cframework_os_WriteString(cframework_os_Stderr(), text); }

// ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~
// Information

typedef enum : uint8 {
	cframework_os_KindFile,
	cframework_os_KindDir,
	cframework_os_KindLink,	// only from ReadDir: Stat follows links
	cframework_os_KindOther,	// devices, pipes, sockets
} FileKind;

// which file it is, whatever its name: the same while the file is changed, renamed or linked under another name
typedef struct {
	uint64 Volume;	// the device (unix) or the volume's serial number (Windows)
	uint64 Number;	// the inode (unix) or the file index (Windows)
} FileIdentity;

typedef struct {
	FileKind Kind;
	uint64 Size;  // in bytes
	Time Modified;
	FileIdentity Identity;
} FileInfo;
DefineRef(FileInfo);

// follows links to what they point at
[[nodiscard]] error cframework_os_Stat(string path, FileInfoRef info);

static inline bool cframework_os_SameFile(FileIdentity a, FileIdentity b) { return a.Volume == b.Volume && a.Number == b.Number; }

// ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~
// Folders

typedef struct {
	string Name;
	FileKind Kind;	// links are reported as links
} DirEntry;
DefineArray(DirEntry);

typedef struct {
	DirEntryList Entries;  // sorted by name, byte by byte; without "." and ".."
	charList names;			  // the names' bytes
} DirListing;
DefineRef(DirListing);

// one level; walking a tree is the caller's loop. Free with DeleteDirListing.
[[nodiscard]] error cframework_os_ReadDir(AllocatorRef allocator, string path, DirListingRef listing);
void cframework_os_DeleteDirListing(DirListingRef listing);	 // usable with Deferred

// makes the folder and any missing folders above it; nil if it is there already
[[nodiscard]] error cframework_os_MkdirAll(string path, FileOptions options);

// a file, or a folder that is empty (os.ErrDirNotEmpty when it is not)
[[nodiscard]] error cframework_os_Remove(string path);

// removes it and everything inside; links are removed, never followed; nil if it is not there
[[nodiscard]] error cframework_os_RemoveAll(string path);

// moves within one file system, replacing `to` atomically if it is there
[[nodiscard]] error cframework_os_Rename(string from, string to);

// the process's current folder, from the allocator; free with strings.Delete
[[nodiscard]] error cframework_os_Getwd(AllocatorRef allocator, stringRef path);

// ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~
// The command line and the environment

// the command line, the program's name first, as views valid until Main returns; C's argv and argc in one
static inline stringArrayMC cframework_os_Args(void) { return cframeworkProgramArguments(); }

// one of this process's environment variables, as a view of the environment itself; false when it is not set.
// cframework never changes its own environment, so the view stays valid.
bool cframework_os_LookupEnv(string name, stringRef value);

// ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~
// The package: cframework_os_<Name> above is called or read as os.<Name>. The table is constant, so an optimised
// build calls the functions directly and folds the constants.

typedef struct {
	typeof(cframework_os_ReadFile)* ReadFile cframeworkMustUse;
	typeof(cframework_os_WriteFile)* WriteFile cframeworkMustUse;
	typeof(cframework_os_WriteFileString)* WriteFileString cframeworkMustUse;
	typeof(cframework_os_Open)* Open cframeworkMustUse;
	typeof(cframework_os_Close)* Close;
	typeof(cframework_os_Read)* Read cframeworkMustUse;
	typeof(cframework_os_Write)* Write cframeworkMustUse;
	typeof(cframework_os_WriteString)* WriteString cframeworkMustUse;
	typeof(cframework_os_Sync)* Sync cframeworkMustUse;
	typeof(cframework_os_Stdin)* Stdin;
	typeof(cframework_os_Stdout)* Stdout;
	typeof(cframework_os_Stderr)* Stderr;
	typeof(cframework_os_WriteStdout)* WriteStdout;
	typeof(cframework_os_WriteStderr)* WriteStderr;
	typeof(cframework_os_Stat)* Stat cframeworkMustUse;
	typeof(cframework_os_SameFile)* SameFile;
	typeof(cframework_os_ReadDir)* ReadDir cframeworkMustUse;
	typeof(cframework_os_DeleteDirListing)* DeleteDirListing;
	typeof(cframework_os_MkdirAll)* MkdirAll cframeworkMustUse;
	typeof(cframework_os_Remove)* Remove cframeworkMustUse;
	typeof(cframework_os_RemoveAll)* RemoveAll cframeworkMustUse;
	typeof(cframework_os_Rename)* Rename cframeworkMustUse;
	typeof(cframework_os_Getwd)* Getwd cframeworkMustUse;
	typeof(cframework_os_Args)* Args;
	typeof(cframework_os_LookupEnv)* LookupEnv;
	FilePermissions PermissionsDefault;
	FilePermissions PermissionsPrivate;
	FilePermissions PermissionsExecutable;
	FileOpen ForReading;
	FileOpen ForWriting;
	FileOpen ForAppending;
	FileOpen ForWritingNew;
	FileKind KindFile;
	FileKind KindDir;
	FileKind KindLink;
	FileKind KindOther;
	error ErrNotADir;
	error ErrIsADir;
	error ErrDirNotEmpty;
	error ErrNameTooLong;
} cframeworkOsPackage;

[[maybe_unused]] static cframeworkOsPackage const os = {
	.ReadFile = cframework_os_ReadFile,
	.WriteFile = cframework_os_WriteFile,
	.WriteFileString = cframework_os_WriteFileString,
	.Open = cframework_os_Open,
	.Close = cframework_os_Close,
	.Read = cframework_os_Read,
	.Write = cframework_os_Write,
	.WriteString = cframework_os_WriteString,
	.Sync = cframework_os_Sync,
	.Stdin = cframework_os_Stdin,
	.Stdout = cframework_os_Stdout,
	.Stderr = cframework_os_Stderr,
	.WriteStdout = cframework_os_WriteStdout,
	.WriteStderr = cframework_os_WriteStderr,
	.Stat = cframework_os_Stat,
	.SameFile = cframework_os_SameFile,
	.ReadDir = cframework_os_ReadDir,
	.DeleteDirListing = cframework_os_DeleteDirListing,
	.MkdirAll = cframework_os_MkdirAll,
	.Remove = cframework_os_Remove,
	.RemoveAll = cframework_os_RemoveAll,
	.Rename = cframework_os_Rename,
	.Getwd = cframework_os_Getwd,
	.Args = cframework_os_Args,
	.LookupEnv = cframework_os_LookupEnv,
	.PermissionsDefault = cframework_os_PermissionsDefault,
	.PermissionsPrivate = cframework_os_PermissionsPrivate,
	.PermissionsExecutable = cframework_os_PermissionsExecutable,
	.ForReading = cframework_os_ForReading,
	.ForWriting = cframework_os_ForWriting,
	.ForAppending = cframework_os_ForAppending,
	.ForWritingNew = cframework_os_ForWritingNew,
	.KindFile = cframework_os_KindFile,
	.KindDir = cframework_os_KindDir,
	.KindLink = cframework_os_KindLink,
	.KindOther = cframework_os_KindOther,
	.ErrNotADir = &cframework_os_ErrNotADir,
	.ErrIsADir = &cframework_os_ErrIsADir,
	.ErrDirNotEmpty = &cframework_os_ErrDirNotEmpty,
	.ErrNameTooLong = &cframework_os_ErrNameTooLong,
};

#endif
