#ifndef cframework_commandline_h
#define cframework_commandline_h

//
// cframework/commandline: commands, options and operands, declared once in tables; parsing and help come from
// the tables. design.md section 12 ("Command line"); under-the-hood.md section 6.
//
//		uint16 mtu = 1400;
//		bool verbose = false;
//
//		Option runOptions[] = {
//			NewSettingsFileOption('f', "config", "/etc/gatewayd.conf", "the settings file"),
//			NewUint16Option(0, "mtu", &mtu, "largest packet offered to peers", 576, 1500),
//			NewBoolOption('v', "verbose", &verbose, "say what happens"),
//		};
//		Command commands[] = {
//			NewCommand("run", RunDaemon, runOptions, "connect this device to the relay"),
//			NewCommand("version", PrintVersion, NoOptions, "print the version and exit"),
//		};
//		return commandline.Run(NewArrayOf(Command, commands), runtime.Allocator(), os.Args());
//
// A program without commands has one command with an empty name. One way to write each thing: a long name and an
// optional one-letter alias; the value is always the next argument; options come first, then operands, and a bare
// `--` ends the options; a Bool is off unless given. `-h` / `--help` is generated at every level. A wrong command
// line prints what was wrong and returns errors.Usage, which exits with status 2.
//
// A settings file sets the same options before the command line does, which wins: `key value` lines, `#` comments,
// the keys being the long names, every value checked as on the command line.
//
//		# /etc/gatewayd.conf
//		mtu      1400
//		verbose  true
//

#include <cframework/memory>
#include <cframework/strings>
#include <cframework/types>

// ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~
// Options

typedef enum : uint8 {
	cframeworkOptionNone,	// the entry in NoOptions
	cframeworkOptionBool,
	cframeworkOptionString,
	cframeworkOptionChoice,
	cframeworkOptionSigned,
	cframeworkOptionUnsigned,
	cframeworkOptionDuration,
	cframeworkOptionSettingsFile,
} cframeworkOptionKind;

// reads a settings file; only a settings-file option names it, so a program without one never carries the filesystem's
// code
typedef error (*cframeworkSettingsReader)(AllocatorRef allocator, string path, byteArrayRef contents);
[[nodiscard]] error cframeworkReadSettings(AllocatorRef allocator, string path, byteArrayRef contents);

typedef struct {
	cframeworkOptionKind kind;
	char alias;	 // 0: none
	string name;
	string help;
	pointer target;
	usize size;	 // of an integer target
	int64 signedMinimum;
	int64 signedMaximum;
	uint64 unsignedMinimum;
	uint64 unsignedMaximum;
	string choices;		 // "error,info,debug"
	string settingsFile;  // a settings file's default path
	cframeworkSettingsReader readSettings;
} Option;
DefineRef(Option);
DefineArray(Option);

// the target must be a pointer to T: anything else is a compile error
#define cframeworkOptionTarget(target, T) \
	__builtin_choose_expr(__builtin_types_compatible_p(typeof(target), T*), (pointer)(target), (void)0)

#define cframeworkOption(kind, alias, name, target, T, help, signedMinimum, signedMaximum, unsignedMinimum, unsignedMaximum, choices) \
	{(kind),                                                                                                                    \
	 (alias),                                                                                                                   \
	 cframeworkStringInitializer(name),                                                                                           \
	 cframeworkStringInitializer(help),                                                                                           \
	 cframeworkOptionTarget(target, T),                                                                                           \
	 sizeof(T),                                                                                                                 \
	 (signedMinimum),                                                                                                           \
	 (signedMaximum),                                                                                                           \
	 (unsignedMinimum),                                                                                                         \
	 (unsignedMaximum),                                                                                                         \
	 choices,                                                                                                                   \
	 cframeworkNoChoices,                                                                                                          \
	 nil}

#define cframeworkNoChoices {nil, 0}

// a flag: off unless given
#define NewBoolOption(alias, name, target, help) \
	cframeworkOption(cframeworkOptionBool, alias, name, target, bool, help, 0, 0, 0, 0, cframeworkNoChoices)

#define NewStringOption(alias, name, target, help) \
	cframeworkOption(cframeworkOptionString, alias, name, target, string, help, 0, 0, 0, 0, cframeworkNoChoices)

// one of a fixed list, written "error,info,debug"
#define NewChoiceOption(alias, name, target, choices, help) \
	cframeworkOption(cframeworkOptionChoice, alias, name, target, string, help, 0, 0, 0, 0, cframeworkStringInitializer(choices))

// Go's syntax: 30s, 1m30s, 250ms
#define NewDurationOption(alias, name, target, help) \
	cframeworkOption(cframeworkOptionDuration, alias, name, target, Duration, help, 0, 0, 0, 0, cframeworkNoChoices)

// integers, within minimum and maximum; for the whole range pass the type's own, e.g. uint16Min, uint16Max
#define NewInt8Option(alias, name, target, help, minimum, maximum) \
	cframeworkOption(cframeworkOptionSigned, alias, name, target, int8, help, minimum, maximum, 0, 0, cframeworkNoChoices)
#define NewInt16Option(alias, name, target, help, minimum, maximum) \
	cframeworkOption(cframeworkOptionSigned, alias, name, target, int16, help, minimum, maximum, 0, 0, cframeworkNoChoices)
#define NewInt32Option(alias, name, target, help, minimum, maximum) \
	cframeworkOption(cframeworkOptionSigned, alias, name, target, int32, help, minimum, maximum, 0, 0, cframeworkNoChoices)
#define NewInt64Option(alias, name, target, help, minimum, maximum) \
	cframeworkOption(cframeworkOptionSigned, alias, name, target, int64, help, minimum, maximum, 0, 0, cframeworkNoChoices)
#define NewUint8Option(alias, name, target, help, minimum, maximum) \
	cframeworkOption(cframeworkOptionUnsigned, alias, name, target, uint8, help, 0, 0, minimum, maximum, cframeworkNoChoices)
#define NewUint16Option(alias, name, target, help, minimum, maximum) \
	cframeworkOption(cframeworkOptionUnsigned, alias, name, target, uint16, help, 0, 0, minimum, maximum, cframeworkNoChoices)
#define NewUint32Option(alias, name, target, help, minimum, maximum) \
	cframeworkOption(cframeworkOptionUnsigned, alias, name, target, uint32, help, 0, 0, minimum, maximum, cframeworkNoChoices)
#define NewUint64Option(alias, name, target, help, minimum, maximum) \
	cframeworkOption(cframeworkOptionUnsigned, alias, name, target, uint64, help, 0, 0, minimum, maximum, cframeworkNoChoices)

// The file is read before the command line, which wins. A missing default file is fine: the defaults stand. A file
// named on the command line must be there. A boolean takes `true` or `false`, and a key alone means `true`. An
// unknown key, a key set twice, or a value the option refuses, is a wrong command line: "gatewayd.conf:12: mtu:
// 9000 is outside 576-1500". Its strings stay valid until the command returns.
#define NewSettingsFileOption(letter, longName, defaultPath, text)                                                        \
	{.kind = cframeworkOptionSettingsFile, .alias = (letter), .name = cframeworkStringInitializer(longName),                     \
	 .help = cframeworkStringInitializer(text), .settingsFile = cframeworkStringInitializer(defaultPath), .readSettings = cframeworkReadSettings}

// for a command that takes no options
extern Option const NoOptions[1];

// ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~
// Commands

// what a command runs: handed the allocator commandline.Run was given, and what follows its options
typedef error (*CommandCode)(AllocatorRef allocator, stringArrayMC operands);

typedef struct {
	string name;  // "" for a program without commands
	string help;
	CommandCode code;
	OptionRefMC options;
	usize optionCount;
} Command;
DefineRef(Command);
DefineArray(Command);

#define NewCommand(name, code, options, help) \
	{cframeworkStringInitializer(name), cframeworkStringInitializer(help), (code), (options), sizeof(options) / sizeof((options)[0])}

[[nodiscard]] error cframework_commandline_Run(CommandArray commands, AllocatorRef allocator, stringArrayMC arguments);

// parses `arguments` (os.Args(), the program's name first), fills the options' variables and runs the chosen command:
// its error, nil after printing help, or errors.Usage after printing what was wrong

// ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~ ~~~~
// The package: cframework_commandline_<Name> above is called or read as commandline.<Name>. The table is constant, so an
// optimised build calls the functions directly and folds the constants.

typedef struct {
	typeof(cframework_commandline_Run)* Run cframeworkMustUse;
} cframeworkCommandlinePackage;

[[maybe_unused]] static cframeworkCommandlinePackage const commandline = {
	.Run = cframework_commandline_Run,
};

#endif
