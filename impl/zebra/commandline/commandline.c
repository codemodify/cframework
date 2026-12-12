#include <cframework/chrono>
#include <cframework/commandline>
#include <cframework/strconv>
#include <cframework/strings>

#include <stdio.h>	// help goes to stdout, what was wrong goes to stderr

// One pass over the arguments: the command (unless the program has none), then options until the first operand
// or a bare `--`, then everything left as operands. Help is generated from the tables; text is composed in a
// StringBuilder from the allocator and written in one go.

Option const NoOptions[1] = {{.kind = cframeworkOptionNone}};

typedef struct {
	string program;	 // the program's name, without its folder
	CommandRefMC command;
	bool single;  // a program without commands
	AllocatorRef allocator;
} CommandLine;
DefineRef(CommandLine);

// ~~~~ small helpers

static bool lineStartsWith(string text, string start) {
	return text.Length >= start.Length && memcmp(text.Data, start.Data, start.Length) == 0;
}

// the program's name as its user calls it: no folder, and no ".exe" on Windows
static string lineBaseName(string path) {
	usize start = 0;
	for (usize i = 0; i < path.Length; i++) {
		if (path.Data[i] == '/' || path.Data[i] == '\\') {
			start = i + 1;
		}
	}
	string name = part(path, start, path.Length);
	if (name.Length > 4) {
		string extension = part(name, name.Length - 4, name.Length);
		char lower[4];
		for (usize i = 0; i < 4; i++) {
			lower[i] = extension.Data[i] >= 'A' && extension.Data[i] <= 'Z' ? (char)(extension.Data[i] + 32) : extension.Data[i];
		}
		if (memcmp(lower, ".exe", 4) == 0) {
			name = part(name, 0, name.Length - 4);
		}
	}
	return name;
}

static void lineWrite(FILE* stream, StringBuilderRefMC builder) {
	string text = strings.Text(builder);
	fwrite(text.Data, 1, text.Length, stream);
	fflush(stream);
}

// "gatewayd run" or just "tool"
static void lineAppendCaller(StringBuilderRef builder, CommandLineRefMC line) {
	strings.Append(builder, line->program);
	if (!line->single && line->command != nil) {
		strings.AppendFormat(builder, " {}", FormatString(line->command->name));
	}
}

// ~~~~ help

static usize lineSpaces(StringBuilderRef builder, usize count) {
	for (usize i = 0; i < count; i++) {
		strings.Append(builder, NewStringOf(" "));
	}
	return count;
}

static bool lineFullRange(OptionRefMC option) {
	switch (option->size) {
		case 1:
			return option->kind == cframeworkOptionSigned ? option->signedMinimum == int8Min && option->signedMaximum == int8Max
													   : option->unsignedMinimum == 0 && option->unsignedMaximum == uint8Max;
		case 2:
			return option->kind == cframeworkOptionSigned ? option->signedMinimum == int16Min && option->signedMaximum == int16Max
													   : option->unsignedMinimum == 0 && option->unsignedMaximum == uint16Max;
		case 4:
			return option->kind == cframeworkOptionSigned ? option->signedMinimum == int32Min && option->signedMaximum == int32Max
													   : option->unsignedMinimum == 0 && option->unsignedMaximum == uint32Max;
		default:
			return option->kind == cframeworkOptionSigned ? option->signedMinimum == int64Min && option->signedMaximum == int64Max
													   : option->unsignedMinimum == 0 && option->unsignedMaximum == uint64Max;
	}
}

static int64 lineReadSigned(OptionRefMC option) {
	switch (option->size) {
		case 1: return *(int8Ref)option->target;
		case 2: return *(int16Ref)option->target;
		case 4: return *(int32Ref)option->target;
		default: return *(int64Ref)option->target;
	}
}

static uint64 lineReadUnsigned(OptionRefMC option) {
	switch (option->size) {
		case 1: return *(uint8Ref)option->target;
		case 2: return *(uint16Ref)option->target;
		case 4: return *(uint32Ref)option->target;
		default: return *(uint64Ref)option->target;
	}
}

// "-f, --config <value>" or "      --mtu <576-1500>"
static void lineAppendOptionName(StringBuilderRef builder, OptionRefMC option) {
	if (option->alias != 0) {
		char alias[2] = {'-', option->alias};
		strings.AppendFormat(builder, "  {}, --{}", FormatString((string){alias, 2}), FormatString(option->name));
	} else {
		strings.AppendFormat(builder, "      --{}", FormatString(option->name));
	}
	switch (option->kind) {
		case cframeworkOptionString:
			strings.Append(builder, NewStringOf(" <value>"));
			break;
		case cframeworkOptionChoice:
			strings.Append(builder, NewStringOf(" <choice>"));
			break;
		case cframeworkOptionDuration:
			strings.Append(builder, NewStringOf(" <duration>"));
			break;
		case cframeworkOptionSettingsFile:
			strings.Append(builder, NewStringOf(" <file>"));
			break;
		case cframeworkOptionSigned:
			if (lineFullRange(option)) {
				strings.Append(builder, NewStringOf(" <number>"));
			} else {
				strings.AppendFormat(builder, " <{}-{}>", FormatInt(option->signedMinimum), FormatInt(option->signedMaximum));
			}
			break;
		case cframeworkOptionUnsigned:
			if (lineFullRange(option)) {
				strings.Append(builder, NewStringOf(" <number>"));
			} else {
				strings.AppendFormat(builder, " <{}-{}>", FormatUint(option->unsignedMinimum), FormatUint(option->unsignedMaximum));
			}
			break;
		case cframeworkOptionBool:
		case cframeworkOptionNone:
			break;
	}
}

// the help, with the choices and the current value as the default
static void lineAppendOptionHelp(StringBuilderRef builder, OptionRefMC option) {
	strings.Append(builder, option->help);
	switch (option->kind) {
		case cframeworkOptionChoice: {
			strings.Append(builder, NewStringOf(": "));
			for (usize i = 0; i < option->choices.Length; i++) {
				char current = option->choices.Data[i];
				strings.Append(builder, current == ',' ? NewStringOf(", ") : (string){&option->choices.Data[i], 1});
			}
			string chosen = *(stringRef)option->target;
			if (chosen.Length > 0) {
				strings.AppendFormat(builder, " (default {})", FormatString(chosen));
			}
			break;
		}
		case cframeworkOptionString: {
			string value = *(stringRef)option->target;
			if (value.Length > 0) {
				strings.AppendFormat(builder, " (default {})", FormatString(value));
			}
			break;
		}
		case cframeworkOptionDuration: {
			Duration value = *(DurationRef)option->target;
			if (value != 0) {
				strings.AppendFormat(builder, " (default {})", FormatDuration(value));
			}
			break;
		}
		case cframeworkOptionSettingsFile:
			strings.AppendFormat(builder, " (default {})", FormatString(option->settingsFile));
			break;
		case cframeworkOptionSigned: {
			int64 value = lineReadSigned(option);
			if (value != 0) {
				strings.AppendFormat(builder, " (default {})", FormatInt(value));
			}
			break;
		}
		case cframeworkOptionUnsigned: {
			uint64 value = lineReadUnsigned(option);
			if (value != 0) {
				strings.AppendFormat(builder, " (default {})", FormatUint(value));
			}
			break;
		}
		case cframeworkOptionBool:
		case cframeworkOptionNone:
			break;
	}
}

static usize lineOptionNameWidth(OptionRefMC option) {
	byte storage[256];
	StringBuilder name = strings.NewBuilderOf(NewArrayOf(byte, storage), nil, (StringBuilderOptions){});
	lineAppendOptionName(&name, option);
	return strings.Text(&name).Length;
}

static void lineAppendCommandHelp(StringBuilderRef builder, CommandLineRefMC line) {
	CommandRefMC command = line->command;
	strings.Append(builder, NewStringOf("usage: "));
	lineAppendCaller(builder, line);
	strings.Append(builder, NewStringOf(" [options]\n\n"));
	if (command->help.Length > 0) {
		strings.AppendFormat(builder, "{}\n\n", FormatString(command->help));
	}
	strings.Append(builder, NewStringOf("options:\n"));

	Option const help = cframeworkOption(cframeworkOptionBool, 'h', "help", (bool*)nil, bool, "show this help", 0, 0, 0, 0, cframeworkNoChoices);
	usize width = lineOptionNameWidth(&help);
	for (usize i = 0; i < command->optionCount; i++) {
		usize optionWidth = lineOptionNameWidth(&command->options[i]);
		width = optionWidth > width ? optionWidth : width;
	}
	for (usize i = 0; i <= command->optionCount; i++) {
		OptionRefMC option = i < command->optionCount ? &command->options[i] : &help;
		if (option->kind == cframeworkOptionNone) {
			continue;
		}
		usize before = strings.Text(builder).Length;
		lineAppendOptionName(builder, option);
		usize written = strings.Text(builder).Length - before;
		lineSpaces(builder, width + 4 - written);
		lineAppendOptionHelp(builder, option);
		strings.Append(builder, NewStringOf("\n"));
	}
}

static void lineAppendCommandsHelp(StringBuilderRef builder, CommandLineRefMC line, CommandArrayMC commands) {
	strings.AppendFormat(builder, "usage: {} <command> [options]\n\ncommands:\n", FormatString(line->program));
	usize width = 0;
	for (usize i = 0; i < commands.Length; i++) {
		usize length = at(commands, i).name.Length;
		width = length > width ? length : width;
	}
	for (usize i = 0; i < commands.Length; i++) {
		CommandRefMC command = &at(commands, i);
		strings.AppendFormat(builder, "  {}", FormatString(command->name));
		lineSpaces(builder, width + 3 - command->name.Length);
		strings.AppendFormat(builder, "{}\n", FormatString(command->help));
	}
	strings.AppendFormat(builder, "\nrun \"{} <command> --help\" to see a command's options\n", FormatString(line->program));
}

// ~~~~ what was wrong

static error lineWrong(CommandLineRefMC line, StringBuilderRef message) {
	StringBuilder full = strings.NewBuilder(line->allocator, (StringBuilderOptions){});
	lineAppendCaller(&full, line);
	strings.AppendFormat(&full, ": {}\nrun \"", FormatString(strings.Text(message)));
	lineAppendCaller(&full, line);
	strings.Append(&full, line->command != nil ? NewStringOf(" --help\" to see the options\n") : NewStringOf(" --help\" to see the commands\n"));
	lineWrite(stderr, &full);
	strings.DeleteBuilder(&full);
	strings.DeleteBuilder(message);
	return errors.Usage;
}

static StringBuilder lineMessage(CommandLineRefMC line) { return strings.NewBuilder(line->allocator, (StringBuilderOptions){}); }

// ~~~~ setting a value

static void lineStoreSigned(OptionRefMC option, int64 value) {
	switch (option->size) {
		case 1: *(int8Ref)option->target = (int8)value; break;
		case 2: *(int16Ref)option->target = (int16)value; break;
		case 4: *(int32Ref)option->target = (int32)value; break;
		default: *(int64Ref)option->target = value; break;
	}
}

static void lineStoreUnsigned(OptionRefMC option, uint64 value) {
	switch (option->size) {
		case 1: *(uint8Ref)option->target = (uint8)value; break;
		case 2: *(uint16Ref)option->target = (uint16)value; break;
		case 4: *(uint32Ref)option->target = (uint32)value; break;
		default: *(uint64Ref)option->target = value; break;
	}
}

static bool lineIsChoice(OptionRefMC option, string value) {
	usize start = 0;
	for (usize i = 0; i <= option->choices.Length; i++) {
		if (i == option->choices.Length || option->choices.Data[i] == ',') {
			if (strings.Equal(part(option->choices, start, i), value)) {
				return true;
			}
			start = i + 1;
		}
	}
	return false;
}

// nil, or errors.Usage after saying what was wrong; `place` starts the message: "--mtu", or "gatewayd.conf:12: mtu"
static error lineSet(CommandLineRefMC line, OptionRefMC option, string value, string place) {
	StringBuilder message = lineMessage(line);
	switch (option->kind) {
		case cframeworkOptionString:
			*(stringRef)option->target = value;
			break;
		case cframeworkOptionChoice:
			if (!lineIsChoice(option, value)) {
				strings.AppendFormat(&message, "{}: \"{}\" is not one of ", FormatString(place), FormatString(value));
				for (usize i = 0; i < option->choices.Length; i++) {
					char current = option->choices.Data[i];
					strings.Append(&message, current == ',' ? NewStringOf(", ") : (string){&option->choices.Data[i], 1});
				}
				return lineWrong(line, &message);
			}
			*(stringRef)option->target = value;
			break;
		case cframeworkOptionDuration: {
			Duration duration;
			error err = chrono.ParseDuration(value, &duration);
			if (err == strconv.ErrRange) {
				strings.AppendFormat(&message, "{}: \"{}\" is too long", FormatString(place), FormatString(value));
				return lineWrong(line, &message);
			}
			if (err != nil) {
				strings.AppendFormat(&message, "{}: \"{}\" is not a duration, such as 30s, 1m30s or 250ms", FormatString(place),
									FormatString(value));
				return lineWrong(line, &message);
			}
			*(DurationRef)option->target = duration;
			break;
		}
		case cframeworkOptionSigned: {
			int64 number;
			error err = strconv.ParseInt(value, &number);
			if (err == strconv.ErrSyntax) {
				strings.AppendFormat(&message, "{}: \"{}\" is not a number", FormatString(place), FormatString(value));
				return lineWrong(line, &message);
			}
			if (err != nil || number < option->signedMinimum || number > option->signedMaximum) {
				strings.AppendFormat(&message, "{}: {} is outside {}-{}", FormatString(place), FormatString(value),
									FormatInt(option->signedMinimum), FormatInt(option->signedMaximum));
				return lineWrong(line, &message);
			}
			lineStoreSigned(option, number);
			break;
		}
		case cframeworkOptionUnsigned: {
			uint64 number;
			error err = strconv.ParseUint(value, &number);
			if (err == strconv.ErrSyntax) {
				strings.AppendFormat(&message, "{}: \"{}\" is not a number", FormatString(place), FormatString(value));
				return lineWrong(line, &message);
			}
			if (err != nil || number < option->unsignedMinimum || number > option->unsignedMaximum) {
				strings.AppendFormat(&message, "{}: {} is outside {}-{}", FormatString(place), FormatString(value),
									FormatUint(option->unsignedMinimum), FormatUint(option->unsignedMaximum));
				return lineWrong(line, &message);
			}
			lineStoreUnsigned(option, number);
			break;
		}
		case cframeworkOptionBool:
			if (value.Length > 0 && !strings.Equal(value, NewStringOf("true")) && !strings.Equal(value, NewStringOf("false"))) {
				strings.AppendFormat(&message, "{}: \"{}\" is not true or false", FormatString(place), FormatString(value));
				return lineWrong(line, &message);
			}
			*(boolRef)option->target = !strings.Equal(value, NewStringOf("false"));	 // a flag, or a key alone: true
			break;
		case cframeworkOptionSettingsFile:
		case cframeworkOptionNone:
			break;
	}
	strings.DeleteBuilder(&message);
	return nil;
}

// ~~~~ finding things

static OptionRefMC lineOptionNamed(CommandRefMC command, string name) {
	for (usize i = 0; i < command->optionCount; i++) {
		if (command->options[i].kind != cframeworkOptionNone && strings.Equal(command->options[i].name, name)) {
			return &command->options[i];
		}
	}
	return nil;
}

static OptionRefMC lineOptionAliased(CommandRefMC command, char alias) {
	for (usize i = 0; i < command->optionCount; i++) {
		if (command->options[i].kind != cframeworkOptionNone && alias != 0 && command->options[i].alias == alias) {
			return &command->options[i];
		}
	}
	return nil;
}

static void lineHelp(CommandLineRefMC line, CommandArrayMC commands, FILE* stream) {
	StringBuilder help = strings.NewBuilder(line->allocator, (StringBuilderOptions){.Capacity = 1024});
	if (line->command != nil) {
		lineAppendCommandHelp(&help, line);
	} else {
		lineAppendCommandsHelp(&help, line, commands);
	}
	lineWrite(stream, &help);
	strings.DeleteBuilder(&help);
}

// ~~~~ the settings file

// what the command line says about the settings file, before anything else is read; the options are checked
// properly afterwards
static void lineSettingsNamed(CommandRefMC command, OptionRefMC settings, stringArrayMC arguments, usize next, stringRef path,
							  boolRef named, boolRef help) {
	for (; next < arguments.Length; next++) {
		string argument = at(arguments, next);
		if (strings.Equal(argument, NewStringOf("--")) || argument.Length < 2 || argument.Data[0] != '-') {
			return;
		}
		if (strings.Equal(argument, NewStringOf("--help")) || strings.Equal(argument, NewStringOf("-h"))) {
			*help = true;
			return;
		}
		OptionRefMC option = argument.Data[1] == '-' ? lineOptionNamed(command, part(argument, 2, argument.Length))
								: argument.Length == 2 ? lineOptionAliased(command, argument.Data[1])
													   : nil;
		if (option == settings && next + 1 < arguments.Length) {
			*path = at(arguments, next + 1);
			*named = true;
		}
		next += option != nil && option->kind != cframeworkOptionBool;  // its value
	}
}

// "<path>:<line>: " then what was wrong
static error lineSettingsWrong(CommandLineRefMC line, string path, usize number, StringBuilderRef said) {
	StringBuilder message = lineMessage(line);
	strings.AppendFormat(&message, "{}:{}: {}", FormatString(path), FormatUint(number), FormatString(strings.Text(said)));
	strings.DeleteBuilder(said);
	return lineWrong(line, &message);
}

// reads the command's settings file, if it has one, into `contents`, and sets what it says
static error lineSettings(CommandLineRef line, stringArrayMC arguments, usize next, byteArrayRef contents) {
	CommandRefMC command = line->command;
	OptionRefMC settings = nil;
	for (usize i = 0; i < command->optionCount; i++) {
		settings = command->options[i].kind == cframeworkOptionSettingsFile ? &command->options[i] : settings;
	}
	if (settings == nil) {
		return nil;
	}
	string path = settings->settingsFile;
	bool named = false;
	bool help = false;
	lineSettingsNamed(command, settings, arguments, next, &path, &named, &help);
	if (help) {
		return nil;	 // a broken file does not hide the help
	}
	error err = settings->readSettings(line->allocator, path, contents);
	if (err == errors.NotFound && !named) {
		return nil;	 // the defaults stand
	}
	if (err != nil) {
		StringBuilder message = lineMessage(line);
		strings.AppendFormat(&message, "{}: {}", FormatString(path), FormatError(err));
		return lineWrong(line, &message);
	}
	byteArray seen = byteArrayNew(line->allocator, command->optionCount);  // which options the file has set
	if (seen.Length != command->optionCount) {
		return errors.OutOfMemory;
	}
	string rest = StringOfBytes(*contents);
	for (usize number = 1; err == nil && rest.Length > 0; number++) {
		string text = rest;
		if (!strings.Cut(rest, '\n', &text, &rest)) {
			rest = (string){nil, 0};
		}
		text = strings.TrimSpace(text);	 // and a Windows line end
		if (text.Length == 0 || text.Data[0] == '#') {
			continue;
		}
		usize split = 0;
		while (split < text.Length && text.Data[split] != ' ' && text.Data[split] != '\t') {
			split++;
		}
		string key = part(text, 0, split);
		string value = strings.TrimSpace(part(text, split, text.Length));
		OptionRefMC option = lineOptionNamed(command, key);
		StringBuilder said = lineMessage(line);
		if (option == nil || option == settings) {
			strings.AppendFormat(&said, "no setting \"{}\"", FormatString(key));
			err = lineSettingsWrong(line, path, number, &said);
		} else if (at(seen, (usize)(option - command->options)) != 0) {
			strings.AppendFormat(&said, "{} is set already", FormatString(key));
			err = lineSettingsWrong(line, path, number, &said);
		} else if (value.Length == 0 && option->kind != cframeworkOptionBool) {
			strings.AppendFormat(&said, "{} needs a value", FormatString(key));
			err = lineSettingsWrong(line, path, number, &said);
		} else {
			strings.AppendFormat(&said, "{}:{}: {}", FormatString(path), FormatUint(number), FormatString(key));
			err = lineSet(line, option, value, strings.Text(&said));
			strings.DeleteBuilder(&said);
			at(seen, (usize)(option - command->options)) = 1;
		}
	}
	byteArrayDelete(line->allocator, &seen);
	return err;
}

// the options, from `next` on: nil with `next` on the first operand, nil with `helped` after printing help, or errors.Usage
static error lineOptions(CommandLineRef line, CommandArrayMC commands, stringArrayMC arguments, usizeRef next, boolRef helped) {
	while (*next < arguments.Length) {
		string argument = at(arguments, *next);
		if (strings.Equal(argument, NewStringOf("--"))) {
			(*next)++;
			break;
		}
		if (argument.Length < 2 || argument.Data[0] != '-') {
			break;	// the first operand ends the options
		}

		OptionRefMC option;
		if (lineStartsWith(argument, NewStringOf("--"))) {
			string name = part(argument, 2, argument.Length);
			if (strings.Equal(name, NewStringOf("help"))) {
				lineHelp(line, commands, stdout);
				*helped = true;
				return nil;
			}
			for (usize i = 0; i < name.Length; i++) {
				if (name.Data[i] == '=') {
					StringBuilder message = lineMessage(line);
					strings.AppendFormat(&message, "write --{} {}", FormatString(part(name, 0, i)),
										FormatString(part(name, i + 1, name.Length)));
					return lineWrong(line, &message);
				}
			}
			option = lineOptionNamed(line->command, name);
		} else {
			if (argument.Length > 2) {
				StringBuilder message = lineMessage(line);
				OptionRefMC first = lineOptionAliased(line->command, argument.Data[1]);
				if (first != nil && first->kind != cframeworkOptionBool) {
					strings.AppendFormat(&message, "write -{} {}", FormatString(part(argument, 1, 2)),
										FormatString(part(argument, 2, argument.Length)));
				} else {
					strings.Append(&message, NewStringOf("write each option on its own:"));
					for (usize i = 1; i < argument.Length; i++) {
						strings.AppendFormat(&message, " -{}", FormatString(part(argument, i, i + 1)));
					}
				}
				return lineWrong(line, &message);
			}
			if (argument.Data[1] == 'h') {
				lineHelp(line, commands, stdout);
				*helped = true;
				return nil;
			}
			option = lineOptionAliased(line->command, argument.Data[1]);
		}
		if (option == nil) {
			StringBuilder message = lineMessage(line);
			strings.AppendFormat(&message, "unknown option {}", FormatString(argument));
			return lineWrong(line, &message);
		}
		(*next)++;

		if (option->kind == cframeworkOptionBool) {
			*(boolRef)option->target = true;
			continue;
		}
		bool settingsFile = option->kind == cframeworkOptionSettingsFile;	 // read already, before the options
		if (*next >= arguments.Length) {
			StringBuilder message = lineMessage(line);
			strings.AppendFormat(&message, "--{} needs a value", FormatString(option->name));
			return lineWrong(line, &message);
		}
		byte placeStorage[128];
		StringBuilder place = strings.NewBuilderOf(NewArrayOf(byte, placeStorage), nil, (StringBuilderOptions){});
		strings.AppendFormat(&place, "--{}", FormatString(option->name));
		error err = settingsFile ? nil : lineSet(line, option, at(arguments, *next), strings.Text(&place));
		if (err != nil) {
			return err;
		}
		(*next)++;
	}
	return nil;
}

// ~~~~

error cframework_commandline_Run(CommandArray table, AllocatorRef allocator, stringArrayMC arguments) {
	CommandArrayMC commands = CommandArrayView(table);
	Ensure(commands.Length > 0);
	Ensure(allocator != nil);
	CommandLine line = {NewStringOf("program"), nil, false, allocator};
	if (arguments.Length > 0) {
		line.program = lineBaseName(at(arguments, 0));
	}
	line.single = commands.Length == 1 && at(commands, 0).name.Length == 0;

	usize next = 1;
	if (line.single) {
		line.command = &at(commands, 0);
	} else {
		if (next >= arguments.Length) {
			StringBuilder message = lineMessage(&line);
			strings.Append(&message, NewStringOf("a command is needed"));
			return lineWrong(&line, &message);
		}
		string word = at(arguments, next);
		if (strings.Equal(word, NewStringOf("-h")) || strings.Equal(word, NewStringOf("--help"))) {
			lineHelp(&line, commands, stdout);
			return nil;
		}
		for (usize i = 0; i < commands.Length; i++) {
			if (strings.Equal(at(commands, i).name, word)) {
				line.command = &at(commands, i);
			}
		}
		if (line.command == nil) {
			StringBuilder message = lineMessage(&line);
			strings.AppendFormat(&message, "unknown command \"{}\"", FormatString(word));
			return lineWrong(&line, &message);
		}
		next++;
	}

	byteArray settings = {};  // the settings file's text, which its strings are views of
	error err = lineSettings(&line, arguments, next, &settings);
	bool helped = false;
	err = err != nil ? err : lineOptions(&line, commands, arguments, &next, &helped);
	if (err == nil && !helped) {
		err = line.command->code(allocator, part(arguments, next, arguments.Length));
	}
	byteArrayDelete(allocator, &settings);
	return err;
}
