//
// tasks: Go-style tasks on one event loop. Each reads top to bottom; a call that waits lets the loop's other tasks
// run. Here a server answers every connection with a task of its own, and a client task calls it three times.
//
//		brick build && output/linux-amd64-debug/tasks
//

#include <cframework/concurrency/eventloop>
#include <cframework/concurrency/tasks>
#include <cframework/network/net>
#include <cframework/os>
#include <cframework/runtime>
#include <cframework/strings>

typedef struct {
	EventLoopRef loop;
	SocketRef listener;
	Address at;
} Service;
DefineRef(Service);

// one connection: what it hears comes back with "echo: " before it
static error Echo(pointer context) {
	SocketRef connection = context;
	byte heard[64];
	usize count = 0;
	error err = net.Receive(connection, NewArrayOf(byte, heard), &count);	// waits; the loop's other tasks run
	err = err != nil ? err : net.SendString(connection, NewStringOf("echo: "), nil);
	err = err != nil ? err : net.Send(connection, byteArrayView(part(NewArrayOf(byte, heard), 0, count)), nil);
	net.DeleteSocket(&connection);
	return err;
}

// accepts until cancelled; every connection gets a task of its own, which frees itself when it ends
static error Serve(pointer context) {
	ServiceRef service = context;
	for (;;) {
		SocketRef connection = nil;
		error err = net.Accept(service->listener, memory.System(), &connection, nil);
		if (err != nil) {
			return err == errors.Cancelled ? nil : err;	 // cancelled: the loop is about to end
		}
		err = tasks.Go(service->loop, Echo, connection, (TaskOptions){.Name = NewStringOf("echo")});
		if (err != nil) {
			net.DeleteSocket(&connection);
			return err;
		}
	}
}

static error Call(ServiceRef service, string words) {
	Deferred(net, DeleteSocket) SocketRef socket = nil;
	error err = net.Dial(memory.System(), net.Tcp, strings.Format("{}", FormatAddress(service->at)), &socket);	// the task waits
	err = err != nil ? err : net.SendString(socket, words, nil);
	byte answer[64];
	usize count = 0;
	err = err != nil ? err : net.Receive(socket, NewArrayOf(byte, answer), &count);
	if (err == nil) {
		os.WriteStdout(strings.Format("{} -> {}\n", FormatString(words), FormatString((string){(char const*)answer, count})));
	}
	return err;
}

typedef struct {
	ServiceRef service;
	TaskRef server;
} Client;
DefineRef(Client);

static error CallThreeTimes(pointer context) {
	ClientRef client = context;
	string words[] = {NewStringOf("one"), NewStringOf("two"), NewStringOf("three")};
	error err = nil;
	for (usize i = 0; err == nil && i < 3; i++) {
		err = Call(client->service, words[i]);
		chrono.Sleep(10 * chrono.Millisecond);	// only this task sleeps
	}
	tasks.Cancel(client->server);			 // its Accept returns errors.Cancelled, and it ends
	error served = tasks.Wait(client->server);	 // waits for it: its error
	return err != nil ? err : served;
}

error Main() {
	AllocatorRef allocator = runtime.Allocator();
	Service service = {.loop = eventloop.New(allocator)};
	error err = service.loop != nil ? nil : errors.OutOfMemory;
	err = err != nil ? err : net.Listen(allocator, net.Tcp, NewStringOf("127.0.0.1:0"), (ListenOptions){}, &service.listener);
	err = err != nil ? err : net.LocalAddress(service.listener, &service.at);
	Client client = {.service = &service};
	client.server = err == nil ? tasks.New(service.loop, Serve, &service, (TaskOptions){.Name = NewStringOf("server")}) : nil;
	TaskRef calling = err == nil ? tasks.New(service.loop, CallThreeTimes, &client, (TaskOptions){.Name = NewStringOf("client")}) : nil;
	err = err != nil ? err : client.server != nil && calling != nil ? eventloop.Run(service.loop) : errors.OutOfMemory;	// until all have ended
	tasks.Delete(&calling);
	tasks.Delete(&client.server);
	if (service.listener != nil) {
		net.DeleteSocket(&service.listener);
	}
	eventloop.Delete(&service.loop);
	return err;
}
