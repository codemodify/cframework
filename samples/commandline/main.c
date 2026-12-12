//
// commandline: commands and options declared in tables; parsing, range checks, --help and a settings file come
// from the tables.
//
//		brick build
//		output/linux-amd64-debug/commandline greet --name you --times 2
//		output/linux-amd64-debug/commandline greet --times 9			// refused: 9 is outside 1-5
//		output/linux-amd64-debug/commandline --help
//		printf 'name you\nmood warm\n' > greet.conf && output/linux-amd64-debug/commandline greet
//

#include <cframework/chrono>
#include <cframework/commandline>
#include <cframework/os>
#include <cframework/runtime>

// the options: plain variables with their defaults; the settings file, then the command line, change them
static string name = NewStringOf("world");
static uint8 times = 1;
static string mood = NewStringOf("plain");
static Duration pause;
static bool excited;

static Option greetOptions[] = {
	NewSettingsFileOption('c', "config", "greet.conf", "a settings file with these options"),
	NewStringOption('n', "name", &name, "who to greet"),
	NewUint8Option('t', "times", &times, "how many times", 1, 5),
	NewChoiceOption('m', "mood", &mood, "plain,warm,formal", "how to say it"),
	NewDurationOption('p', "pause", &pause, "between two greetings: 100ms, 1s, ..."),
	NewBoolOption('e', "excited", &excited, "end with an exclamation mark"),
};

static error Greet(AllocatorRef allocator, stringArrayMC operands) {
	(void)allocator;
	string greeting = strings.Equal(mood, NewStringOf("warm"))	  ? NewStringOf("hi there")
					  : strings.Equal(mood, NewStringOf("formal")) ? NewStringOf("good day")
																   : NewStringOf("hello");
	for (uint8 i = 0; i < times; i++) {
		os.WriteStdout(strings.Format("{}, {}{}\n", FormatString(greeting), FormatString(name), FormatString(excited ? NewStringOf("!") : NewStringOf(""))));
		chrono.Sleep(pause);
	}
	if (len(operands) > 0) {
		os.WriteStdout(strings.Format("and {} more words after the options\n", FormatUint(len(operands))));
	}
	return nil;
}

static error Version(AllocatorRef allocator, stringArrayMC operands) {
	(void)allocator, (void)operands;
	os.WriteStdout(strings.Format("commandline 1.0\n"));
	return nil;
}

static Command commands[] = {
	NewCommand("greet", Greet, greetOptions, "greet someone"),
	NewCommand("version", Version, NoOptions, "print the version"),
};

// a wrong command line says what is wrong and exits with 2; an error from a command is printed, and exits with 1
error Main() { return commandline.Run(NewArrayOf(Command, commands), runtime.Allocator(), os.Args()); }
