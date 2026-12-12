#include <cframework/testing>

#include <cframework/os>

#include <stdlib.h>	 // getenv, to compare with
#include <string.h>

Test(cframework/os, LookupEnvReadsTheEnvironment) {
	string value;
	Check(os.LookupEnv(NewStringOf("PATH"), &value));
	Check(value.Length > 0 && strlen(getenv("PATH")) == value.Length);
	Check(!os.LookupEnv(NewStringOf("CFRAMEWORK_NOT_SET_ANYWHERE"), &value));
	Check(value.Length == 0);
	Check(!os.LookupEnv(NewStringOf("PA=TH"), &value));	 // no name holds `=`
	Check(!os.LookupEnv(NewStringOf(""), &value));
}
