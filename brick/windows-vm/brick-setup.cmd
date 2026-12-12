@echo off
rem brick's Windows test VM, at the first sign-in: the agent, started at every sign-in; no sleep, no updates,
rem no virus scans of the test files; then a mark on the exchange disk, and off.
rem %1 is the setup disk's drive.
mkdir C:\brick
copy /y %1\brick-agent.exe C:\brick\agent.exe
reg add "HKCU\Software\Microsoft\Windows\CurrentVersion\Run" /v brick-agent /t REG_SZ /d "C:\brick\agent.exe" /f
reg add "HKCU\Software\Microsoft\Windows\CurrentVersion\Explorer\Serialize" /v StartupDelayInMSec /t REG_DWORD /d 0 /f
powercfg /change standby-timeout-ac 0
powercfg /change monitor-timeout-ac 0
powercfg /hibernate off
reg add "HKLM\SOFTWARE\Policies\Microsoft\Windows\WindowsUpdate\AU" /v NoAutoUpdate /t REG_DWORD /d 1 /f
powershell -NoProfile -Command "Add-MpPreference -ExclusionPath 'C:\brick','D:\','E:\','F:\','G:\'"
rem the mark lands on the exchange disk when the install had it attached as a USB stick
for %%d in (D E F G H I J) do @if exist %%d:\brick-exchange echo installed> %%d:\installed
shutdown /s /t 5 /f
