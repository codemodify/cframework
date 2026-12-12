// a send can fail, or send only a part: its error cannot be ignored
#include <cframework/network/net>
void Example(SocketRef socket, string text);
void Example(SocketRef socket, string text) {
#ifndef cframework_negative_control
	net.Send(socket, BytesOf(text), nil);
#else
	if (net.Send(socket, BytesOf(text), nil) != nil) {
		return;
	}
#endif
}
