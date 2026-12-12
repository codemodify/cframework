//
// Step 5 of 10: memory.
//
// In C, malloc and free are global, and nothing says whether a function allocates. cframework code allocates from an
// allocator it is handed, so a function that allocates says so: it takes an AllocatorRef. The first one comes from
// runtime.Allocator(): a program asks for it once, at its top, and hands it down.
//
//		Service* web = calloc(1, sizeof *web);		ServiceRef web = NewValue(allocator, Service);
//		free(web);									DeleteValue(allocator, &web);
//
// NewValue gives zeroed memory, or nil when there is none. DeleteValue also sets your pointer to nil, so a use
// after it crashes at once instead of quietly reading freed memory.
//
// In Debug, runtime.Allocator() is a memory check. When Main returns, anything never deleted is reported with the
// file and line that allocated it. Try it: remove the DeleteValue line, and run again.
//
//		brick build && output/linux-amd64-debug/05-memory
//

#include <cframework/os>
#include <cframework/runtime>
#include <cframework/strings>

typedef struct {
	string Name;
	uint16 Port;
	bool Up;
} Service;
DefineRef(Service);	 // ServiceRef: a pointer to a Service

error Main() {
	AllocatorRef allocator = runtime.Allocator();
	ServiceRef web = NewValue(allocator, Service);
	if (web == nil) {
		return errors.OutOfMemory;
	}
	os.WriteStdout(strings.Format("a new service starts zeroed: port {}, up {}\n", FormatUint(web->Port), FormatBool(web->Up)));

	web->Name = NewStringOf("web");
	web->Port = 443;
	web->Up = true;
	os.WriteStdout(strings.Format("{} on port {}, up {}\n", FormatString(web->Name), FormatUint(web->Port), FormatBool(web->Up)));

	DeleteValue(allocator, &web);
	os.WriteStdout(strings.Format("deleted, and the pointer is nil: {}\n", FormatBool(web == nil)));
	return nil;
}
