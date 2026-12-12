#include <cframework/os>

// What every platform shares: the block's errors.

cframeworkDefinePackageError(os, ErrNotADir, "not a folder");
cframeworkDefinePackageError(os, ErrIsADir, "is a folder");
cframeworkDefinePackageError(os, ErrDirNotEmpty, "folder not empty");
cframeworkDefinePackageError(os, ErrNameTooLong, "name too long");
