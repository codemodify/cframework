#ifndef cframework_strconv_h
#define cframework_strconv_h

//
// cframework/strconv: text to numbers and back, as Go's strconv. Numbers to text are the strings block's
// formatting: strings.Format("{}", FormatInt(port)).
// design.md section 6 ("Building text").
//
//		uint64 port = 0;
//		error err = strconv.ParseUint(NewStringOf("5959"), &port);	// nil, strconv.ErrSyntax or strconv.ErrRange
//
// On an error the value is left as it was.
//

#include <cframework/types>

cframeworkDeclarePackageError(strconv, ErrSyntax);  // the text is not the expected form
cframeworkDeclarePackageError(strconv, ErrRange);	  // the number does not fit

[[nodiscard]] error cframework_strconv_ParseInt(string text, int64Ref value);	// decimal, with an optional + or -
[[nodiscard]] error cframework_strconv_ParseUint(string text, uint64Ref value);	// decimal digits only
[[nodiscard]] error cframework_strconv_ParseBool(string text, boolRef value);	// "true" or "false"

// ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~
// The package: cframework_strconv_<Name> above is called or read as strconv.<Name>. The table is constant, so an
// optimised build calls the functions directly and folds the constants.

typedef struct {
	typeof(cframework_strconv_ParseInt)* ParseInt cframeworkMustUse;
	typeof(cframework_strconv_ParseUint)* ParseUint cframeworkMustUse;
	typeof(cframework_strconv_ParseBool)* ParseBool cframeworkMustUse;
	error ErrSyntax;
	error ErrRange;
} cframeworkStrconvPackage;

[[maybe_unused]] static cframeworkStrconvPackage const strconv = {
	.ParseInt = cframework_strconv_ParseInt,
	.ParseUint = cframework_strconv_ParseUint,
	.ParseBool = cframework_strconv_ParseBool,
	.ErrSyntax = &cframework_strconv_ErrSyntax,
	.ErrRange = &cframework_strconv_ErrRange,
};

#endif
