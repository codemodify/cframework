# brick's Windows test VM

brick runs Windows programs on real Windows: a Windows 11 VM under qemu with KVM. Each `brick test` for a Windows
target boots it once, runs every test program of the batch, and turns it off; the installed Windows never changes,
because its disk is used in snapshot mode. Without the VM, Windows tests are only linked.

What is here:

- `autounattend.xml`: installs Windows 11 Pro without questions: legacy BIOS and MBR (Setup's TPM, Secure Boot,
  memory and CPU checks switched off), Microsoft's generic installation key (it installs, it does not activate), a
  local administrator `brick` (password `brick`) signed in automatically, no network.
- `brick-setup.cmd`: runs at the first sign-in: installs the agent to start at every sign-in, turns off sleep and
  updates, excludes the test folders from virus scanning, and turns the VM off.
- `agent.c`: the agent, plain Win32 (it must work while cframework's own Windows code is under test). It finds the
  exchange disk, runs each line of `brick-jobs.txt`, writes `results\<n>.out`, `.err` and `.exit`, and turns the
  VM off. `brick build --target windows-amd64 --mode release-safe` here builds it.

## Making the VM

From this folder, with a Windows 11 ISO of your own (24H2 tested), qemu, mtools and xorriso:

```
V=~/.local/share/brick/vms/windows-amd64
mkdir -p $V/setup
brick build --target windows-amd64 --mode release-safe
cp autounattend.xml brick-setup.cmd output/windows-amd64-release-safe/brick-agent.exe $V/setup/
xorriso -as mkisofs -quiet -o $V/setup.iso -J -r -V BRICKSETUP $V/setup/ && rm -r $V/setup
qemu-img create -f qcow2 $V/disk.qcow2 64G
qemu-system-x86_64 -machine q35,accel=kvm -cpu host -smp 4 -m 6144 \
  -drive file=$V/disk.qcow2,if=none,id=system,format=qcow2 -device ide-hd,drive=system,bus=ide.0 \
  -drive file=<your Windows 11 ISO>,if=none,id=windows,media=cdrom,readonly=on -device ide-cd,drive=windows,bus=ide.2 \
  -drive file=$V/setup.iso,if=none,id=setup,media=cdrom,readonly=on -device ide-cd,drive=setup,bus=ide.3 \
  -boot once=d -nic none -display none -rtc base=utc
```

The install takes about ten minutes with KVM and ends with the VM turning itself off. To watch it, add
`-monitor unix:$V/monitor.sock,server,nowait` and take screenshots with `echo "screendump shot.ppm" | socat -
UNIX-CONNECT:$V/monitor.sock`.

## How brick uses it

`brick/vm.c`: a FAT exchange disk (made with `mkfs.fat`, filled and read with `mcopy`) reaches Windows as a USB
stick, since Windows mounts a FAT disk without a partition table only when it is removable. The VM boots with
`-no-reboot`, its system disk with `snapshot=on`. One boot, sign-in, run and turn-off takes about three minutes.
windows-386 programs run in the same 64-bit Windows.
