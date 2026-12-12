// a send takes the variable that holds the reference; an array of messages is not one
#include <cframework/concurrency/channels>
typedef struct {
	uint64 Id;
} Lookup;
DefineRef(Lookup);
DefineChannel(Lookup);
void Example(ChannelRef channel, LookupRef lookup);
void Example(ChannelRef channel, LookupRef lookup) {
	Lookup lookups[1] = {};
#ifndef cframework_negative_control
	(void)lookup;
	LookupChannelSend(channel, lookups);
#else
	(void)lookups;
	LookupChannelSend(channel, &lookup);
#endif
}
