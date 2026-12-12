// a channel of Lookup carries Lookup references: a number is not one
#include <cframework/concurrency/channels>
typedef struct {
	uint64 Id;
} Lookup;
DefineRef(Lookup);
DefineChannel(Lookup);
void Example(ChannelRef channel, LookupRef lookup);
void Example(ChannelRef channel, LookupRef lookup) {
	uint64 number = 5;
#ifndef cframework_negative_control
	(void)lookup;
	LookupChannelSend(channel, &number);
#else
	(void)number;
	LookupChannelSend(channel, &lookup);
#endif
}
