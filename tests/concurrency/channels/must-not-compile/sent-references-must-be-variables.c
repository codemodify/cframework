// a send sets the sender's reference to nil, so it takes a variable the sender owns, not a constant one
#include <cframework/concurrency/channels>
typedef struct {
	uint64 Id;
} Lookup;
DefineRef(Lookup);
DefineChannel(Lookup);
void Example(ChannelRef channel, LookupRefCM fixed, LookupRef lookup);
void Example(ChannelRef channel, LookupRefCM fixed, LookupRef lookup) {
#ifndef cframework_negative_control
	(void)lookup;
	LookupChannelSend(channel, &fixed);
#else
	(void)fixed;
	LookupChannelSend(channel, &lookup);
#endif
}
