// a program without commands
// case: -v --count 3 -f /etc/tool.conf one two
// expect exit: 0
// expect stdout: verbose=true dry=false count=3 file=/etc/tool.conf level=info wait=30s operands=one,two
// case:
// expect stdout: verbose=false dry=false count=1 file= level=info wait=30s operands=
// case: --help
// expect exit: 0
// expect stdout: usage: tool [options]
// expect stdout: counts things, for testing the command line
// expect stdout: -v, --verbose
// expect stdout: --count <1-10>
// expect stdout: how many (default 1)
// expect stdout: --level <choice>
// expect stdout: how much to log: error, info, debug (default info)
// expect stdout: --wait <duration>
// expect stdout: how long to wait (default 30s)
// expect stdout: -h, --help
// case: -h
// expect stdout: usage: tool [options]
// case: --confg x
// expect exit: 2
// expect stderr: tool: unknown option --confg
// expect stderr: run "tool --help" to see the options
// case: --file=/etc/tool.conf
// expect exit: 2
// expect stderr: tool: write --file /etc/tool.conf
// case: -vd
// expect exit: 2
// expect stderr: tool: write each option on its own: -v -d
// case: -f/etc/tool.conf
// expect exit: 2
// expect stderr: tool: write -f /etc/tool.conf
// case: --count
// expect exit: 2
// expect stderr: tool: --count needs a value
// case: --count 11
// expect exit: 2
// expect stderr: tool: --count: 11 is outside 1-10
// case: --count many
// expect exit: 2
// expect stderr: tool: --count: "many" is not a number
// case: --level loud
// expect exit: 2
// expect stderr: tool: --level: "loud" is not one of error, info, debug
// case: --wait 5x
// expect exit: 2
// expect stderr: tool: --wait: "5x" is not a duration
// case: --wait 1m30s -d -- -v
// expect stdout: verbose=false dry=true count=1 file= level=info wait=1m30s operands=-v
// case: one -v
// expect stdout: verbose=false dry=false count=1 file= level=info wait=30s operands=one,-v
#include <cframework/chrono>
#include <cframework/commandline>
#include <cframework/os>
#include <cframework/runtime>
#include <cframework/strings>

#include <stdio.h>

static bool verbose;
static bool dry;
static uint8 count;
static string file;
static string level;
static Duration wait;

static error RunTool(AllocatorRef allocator, stringArrayMC operands) {
	StringBuilder output = strings.NewBuilder(allocator, (StringBuilderOptions){});
	strings.AppendFormat(&output, "verbose={} dry={} count={} file={} level={} wait={} operands=", FormatBool(verbose), FormatBool(dry),
						FormatUint(count), FormatString(file), FormatString(level), FormatDuration(wait));
	for (usize i = 0; i < operands.Length; i++) {
		if (i > 0) {
			strings.Append(&output, NewStringOf(","));
		}
		strings.AppendFormat(&output, "{}", FormatString(at(operands, i)));
	}
	strings.Append(&output, NewStringOf("\n"));
	string text = strings.Text(&output);
	fwrite(text.Data, 1, text.Length, stdout);
	strings.DeleteBuilder(&output);
	return nil;
}

error Main() {
	AllocatorRef allocator = runtime.Allocator();
	stringArrayMC arguments = os.Args();
	count = 1;
	level = NewStringOf("info");
	wait = 30 * chrono.Second;
	Option options[] = {
		NewBoolOption('v', "verbose", &verbose, "more output"),
		NewBoolOption('d', "dry", &dry, "change nothing"),
		NewUint8Option(0, "count", &count, "how many", 1, 10),
		NewStringOption('f', "file", &file, "the file to read"),
		NewChoiceOption(0, "level", &level, "error,info,debug", "how much to log"),
		NewDurationOption(0, "wait", &wait, "how long to wait"),
	};
	Command tool[] = {
		NewCommand("", RunTool, options, "counts things, for testing the command line"),
	};
	return commandline.Run(NewArrayOf(Command, tool), allocator, arguments);
}
