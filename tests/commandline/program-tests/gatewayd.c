// a program with commands, shaped like gatewayd
// case: --help
// expect exit: 0
// expect stdout: usage: gatewayd <command> [options]
// expect stdout: commands:
// expect stdout: connect this device to the relay
// expect stdout: print the version and exit
// expect stdout: run "gatewayd <command> --help" to see a command's options
// case:
// expect exit: 2
// expect stderr: gatewayd: a command is needed
// expect stderr: run "gatewayd --help" to see the commands
// case: start
// expect exit: 2
// expect stderr: gatewayd: unknown command "start"
// case: run --help
// expect stdout: usage: gatewayd run [options]
// expect stdout: -f, --config <value>
// expect stdout: configuration file (default /etc/gatewayd.conf)
// expect stdout: --mtu <576-1500>
// expect stdout: largest packet offered to peers (default 1400)
// expect stdout: -d, --daemon
// case: run --mtu 1200 -d extra
// expect stdout: run: config=/etc/gatewayd.conf mtu=1200 daemon=true operands=1
// case: run --mtu 9000
// expect exit: 2
// expect stderr: gatewayd run: --mtu: 9000 is outside 576-1500
// expect stderr: run "gatewayd run --help" to see the options
// case: version
// expect stdout: gatewayd 0.1
// case: version --mtu 1200
// expect exit: 2
// expect stderr: gatewayd version: unknown option --mtu
// case: diagnose
// expect exit: 1
// expect stderr: error: timeout
#include <cframework/commandline>
#include <cframework/os>
#include <cframework/runtime>
#include <cframework/strings>

#include <stdio.h>

static string configFile;
static uint16 mtu;
static bool daemon;

static void Print(AllocatorRef allocator, StringBuilderRef text) {
	(void)allocator;
	string written = strings.Text(text);
	fwrite(written.Data, 1, written.Length, stdout);
}

static error RunDaemon(AllocatorRef allocator, stringArrayMC operands) {
	StringBuilder output = strings.NewBuilder(allocator, (StringBuilderOptions){});
	strings.AppendFormat(&output, "run: config={} mtu={} daemon={} operands={}\n", FormatString(configFile), FormatUint(mtu), FormatBool(daemon),
						FormatUint(operands.Length));
	Print(allocator, &output);
	strings.DeleteBuilder(&output);
	return nil;
}

static error DiagnoseNetwork(AllocatorRef allocator, stringArrayMC operands) {
	(void)allocator;
	(void)operands;
	return errors.Timeout;	// a command's own error goes out through Main
}

static error PrintVersion(AllocatorRef allocator, stringArrayMC operands) {
	(void)operands;
	StringBuilder output = strings.NewBuilder(allocator, (StringBuilderOptions){});
	strings.AppendFormat(&output, "gatewayd 0.1\n");
	Print(allocator, &output);
	strings.DeleteBuilder(&output);
	return nil;
}

error Main() {
	AllocatorRef allocator = runtime.Allocator();
	stringArrayMC arguments = os.Args();
	configFile = NewStringOf("/etc/gatewayd.conf");
	mtu = 1400;
	Option runOptions[] = {
		NewStringOption('f', "config", &configFile, "configuration file"),
		NewUint16Option(0, "mtu", &mtu, "largest packet offered to peers", 576, 1500),
		NewBoolOption('d', "daemon", &daemon, "run in the background"),
	};
	Command commands[] = {
		NewCommand("run", RunDaemon, runOptions, "connect this device to the relay"),
		NewCommand("diagnose", DiagnoseNetwork, NoOptions, "test the network and exit"),
		NewCommand("version", PrintVersion, NoOptions, "print the version and exit"),
	};
	return commandline.Run(NewArrayOf(Command, commands), allocator, arguments);
}
