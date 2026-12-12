// expect exit: 0
// expect stderr (debug): leak: 64 bytes allocated by strings.NewBuilder, called from the program at 0x
#include <cframework/runtime>
#include <cframework/strings>

error Main() {
	AllocatorRef allocator = runtime.Allocator();
	StringBuilder forgotten = strings.NewBuilder(allocator, (StringBuilderOptions){});
	(void)forgotten;
	return nil;
}
