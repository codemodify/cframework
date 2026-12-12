// a receive can end with the channel closed: its error cannot be ignored
#include <cframework/concurrency/channels>
typedef struct {
	uint64 Id;
} Lookup;
DefineRef(Lookup);
DefineChannel(Lookup);
uint64 Example(ChannelRef channel);
uint64 Example(ChannelRef channel) {
	LookupRef lookup = nil;
#ifndef cframework_negative_control
	LookupChannelReceive(channel, &lookup);
#else
	if (LookupChannelReceive(channel, &lookup) != nil) {
		return 0;
	}
#endif
	return lookup->Id;
}
