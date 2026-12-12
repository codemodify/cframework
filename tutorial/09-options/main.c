//
// Step 9 of 10: options on the command line.
//
// getopt hands you the text, and the checks are yours: is it a number, is it in range, is the option known at all.
// cframework's options are a table: each names its variable, a long name, a one-letter alias, a line of help and, for
// numbers, the range allowed. commandline.Run fills the variables, checks every value, answers -h and --help, and
// for a wrong command line says what is wrong and exits with status 2.
//
// The program's function is handed the allocator and what follows the options (the operands).
//
//		brick build && output/linux-amd64-debug/09-options --help
//		output/linux-amd64-debug/09-options --name world --times 3 --excited
//		output/linux-amd64-debug/09-options -n you everyone else
//		output/linux-amd64-debug/09-options --times 9
//

#include <cframework/commandline>
#include <cframework/os>
#include <cframework/runtime>
#include <cframework/strings>

// the options: plain variables, holding their defaults until the command line changes them
static string name = NewStringOf("world");
static uint8 times = 1;
static bool excited;

static Option options[] = {
	NewStringOption('n', "name", &name, "who to greet"),
	NewUint8Option('t', "times", &times, "how many times", 1, 5),  // anything outside 1 to 5 is refused
	NewBoolOption('e', "excited", &excited, "end with an exclamation mark"),
};

static error Greet(AllocatorRef allocator, stringArrayMC operands) {
	(void)allocator;
	string end = excited ? NewStringOf("!") : NewStringOf(".");
	for (uint8 i = 0; i < times; i++) {
		os.WriteStdout(strings.Format("hello, {}{}\n", FormatString(name), FormatString(end)));
	}
	for (usize i = 0; i < len(operands); i++) {
		os.WriteStdout(strings.Format("and hello, {}{}\n", FormatString(at(operands, i)), FormatString(end)));
	}
	return nil;
}

// a program with no commands is one command with an empty name; with names, it would be `tool greet --name ...`
static Command program[] = {
	NewCommand("", Greet, options, "greets someone"),
};

error Main() { return commandline.Run(NewArrayOf(Command, program), runtime.Allocator(), os.Args()); }
