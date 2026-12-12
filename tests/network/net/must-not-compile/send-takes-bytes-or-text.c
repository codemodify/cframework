// datagrams carry bytes: numbers wider than a byte must be encoded first, in the order the protocol names
#include <cframework/network/net>
error Example(SocketRef socket, Address to);
error Example(SocketRef socket, Address to) {
	uint16 numbers[2] = {1, 2};
	byte bytes[4] = {0, 1, 0, 2};
#ifndef cframework_negative_control
	(void)bytes;
	return net.SendTo(socket, BytesOf(NewArrayOf(uint16, numbers)), to);
#else
	(void)numbers;
	return net.SendTo(socket, BytesOf(NewArrayOf(byte, bytes)), to);
#endif
}
