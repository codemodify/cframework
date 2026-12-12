// a settings file sets the options first, the command line wins; the program writes its files where it runs
// case: run
// expect stdout: mtu=1300 level=debug verbose=true pause=2s name=two words
// case: run --mtu 1200 --log-level info
// expect stdout: mtu=1200 level=info verbose=true pause=2s name=two words
// case: run --config other.conf
// expect stdout: mtu=1400 level=error verbose=false pause=0s name=
// case: run --config missing.conf
// expect exit: 2
// expect stderr: settings-file run: missing.conf: not found
// case: run --config range.conf
// expect exit: 2
// expect stderr: settings-file run: range.conf:3: mtu: 9000 is outside 576-1500
// case: run --config unknown.conf
// expect exit: 2
// expect stderr: settings-file run: unknown.conf:1: no setting "mtuu"
// case: run --config twice.conf
// expect exit: 2
// expect stderr: settings-file run: twice.conf:2: mtu is set already
// case: run --config bool.conf
// expect exit: 2
// expect stderr: settings-file run: bool.conf:1: verbose: "yes" is not true or false
// case: run --config range.conf --help
// expect exit: 0
// expect stdout: -f, --config <file>
// expect stdout: the settings file (default settings-file.conf)
// case: plain
// expect stdout: plain: mtu=1400
#include <cframework/commandline>
#include <cframework/os>
#include <cframework/runtime>
#include <cframework/strings>

static uint16 mtu = 1400;
static string level = NewStringOf("error");
static bool verbose;
static Duration pause;
static string name;

static Option runOptions[] = {
	NewSettingsFileOption('f', "config", "settings-file.conf", "the settings file"),
	NewUint16Option(0, "mtu", &mtu, "largest packet", 576, 1500),
	NewChoiceOption(0, "log-level", &level, "error,info,debug", "how much to log"),
	NewBoolOption('v', "verbose", &verbose, "say what happens"),
	NewDurationOption(0, "pause", &pause, "between tries"),
	NewStringOption(0, "name", &name, "what to call it"),
};

static Option plainOptions[] = {
	NewSettingsFileOption('f', "config", "absent.conf", "a settings file nobody wrote"),
	NewUint16Option(0, "mtu", &mtu, "largest packet", 576, 1500),
};

static error Say(string text) { return os.WriteString(os.Stdout(), text); }

static error Run(AllocatorRef allocator, stringArrayMC operands) {
	(void)operands;
	StringBuilder line = strings.NewBuilder(allocator, (StringBuilderOptions){});
	strings.AppendFormat(&line, "mtu={} level={} verbose={} pause={} name={}\n", FormatUint(mtu), FormatString(level), FormatBool(verbose),
									FormatDuration(pause), FormatString(name));
	error err = Say(strings.Text(&line));
	strings.DeleteBuilder(&line);
	return err;
}

static error Plain(AllocatorRef allocator, stringArrayMC operands) {
	(void)operands;
	StringBuilder line = strings.NewBuilder(allocator, (StringBuilderOptions){});
	strings.AppendFormat(&line, "plain: mtu={}\n", FormatUint(mtu));
	error err = Say(strings.Text(&line));
	strings.DeleteBuilder(&line);
	return err;
}

static Command commands[] = {
	NewCommand("run", Run, runOptions, "print what the settings say"),
	NewCommand("plain", Plain, plainOptions, "the defaults, with no file"),
};

typedef struct {
	char const* path;
	char const* text;
} Written;

static Written const written[] = {
	{"settings-file.conf", "# the defaults for this test\r\n\nmtu 1300\nlog-level   debug\nverbose\npause 2s\nname two words\n"},
	{"other.conf", "verbose false\n"},
	{"range.conf", "# comment\n\nmtu 9000\n"},
	{"unknown.conf", "mtuu 1300\n"},
	{"twice.conf", "mtu 1300\nmtu 1200\n"},
	{"bool.conf", "verbose yes\n"},
};

error Main() {
	AllocatorRef allocator = runtime.Allocator();
	stringArrayMC arguments = os.Args();
	for (usize i = 0; i < sizeof(written) / sizeof(written[0]); i++) {
		string path = {written[i].path, strlen(written[i].path)};
		error err = os.WriteFileString(path, (string){written[i].text, strlen(written[i].text)}, (FileOptions){});
		if (err != nil) {
			return err;
		}
	}
	return commandline.Run(NewArrayOf(Command, commands), allocator, arguments);
}
