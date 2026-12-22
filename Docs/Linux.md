# LGTV Companion on Linux

A background service, a settings window and the `lgtvcli` command line tool, for Bazzite (KDE) and other distributions with systemd, NetworkManager and Qt 6.

## AppImage

Download `LGTV_Companion-...-x86_64.AppImage` from the releases, make it executable and open it. The window offers to install the background service, which asks for your password. After that the downloaded file is no longer needed: **LGTV Companion** is in the application menu. To update, open a newer AppImage and choose *Update service*.

The same without the window, and how to remove it again (the configuration is kept):

    ./LGTV_Companion-*.AppImage --install
    ./LGTV_Companion-*.AppImage --uninstall

It needs systemd, polkit and glibc 2.39 or newer (Bazzite, Fedora 40, Ubuntu 24.04 or later). `Linux/build.sh appimage VERSION` creates it.

## Install

Nothing is layered onto the system. The build runs in a container, and only `/usr/local`, `/etc` and `/var` are written to, which Bazzite keeps when it updates.

```bash
Linux/build.sh
```
```bash
sudo Linux/install.sh --config /path/to/config.json
```

`config.json` comes from the Windows version (`C:\ProgramData\LGTV Companion`) and brings the pairing key along. Without it, leave out `--config`, open **LGTV Companion** from the application menu, choose *Find TVs*, save, and accept the request on the TV. The same without the window:

```bash
sudo lgtv-companiond --add-device "Living room" 192.168.1.50 00:11:22:33:44:55 1
```
```bash
sudo systemctl restart lgtv-companion
```

The last number is the HDMI input of the PC and is optional. To remove everything except the configuration, use `sudo Linux/install.sh --uninstall`.

On the TV, turn on "Turn on via Wi-Fi" / "Quick Start+" like for the Windows version.

## What it does

| Event | TV |
|---|---|
| Boot, resume | on, and to the HDMI input if configured |
| Shutdown, suspend | off |
| Reboot | stays on |
| Displays turned off by the desktop for 2 seconds, and on again | off, on |

On suspend, NetworkManager drops a DHCP address right away and then waits for the hook of LGTV Companion. The service puts the address back until the TV is off.

The state of the displays is read from the kernel, so it does not depend on the desktop environment.

At suspend the network goes down at the same moment. A NetworkManager hook therefore holds it up until the TV is off, for up to 4 seconds.

## Commands

`lgtvcli` has the commands of [the Windows version](Commandline.md), and these that are handled by the service: `-status`, `-autoenable`, `-autodisable`, `-streaming_connect`, `-streaming_disconnect`, `-clearlog`.

For Sunshine or Apollo, enable remote streaming (`"RemoteStream": true` in `config.json`) and add `lgtvcli -streaming_connect` and `lgtvcli -streaming_disconnect` as the *do* and *undo* command. Streaming is not detected automatically.

With `"ExternalAPI": true` the service writes events such as `SYSTEM_DISPLAYS_OFF` as lines to everyone connected to the Unix socket `/run/lgtv-companion/control.sock`. Commands can be written to it in the same way.

## Files

- `/var/lib/lgtv-companion/config.json`: configuration, same format as on Windows. Use the settings window, or edit it as root and restart the service. Readable by root and the group of the user who installed, as it holds the pairing key.
- `/var/lib/lgtv-companion/log.txt`: log. With `"LogLevel": 4` it also contains the pairing key, so remove that before sharing it.

## Not supported yet

User idle mode, multi-monitor topology, automatic detection of streaming, automatic updates and the choice of network adapter (`NicLuid`; the adapter on the subnet of the TV is used).

## Tests

`Linux/build.sh test` runs the service and `lgtvcli` against a simulated TV, logind and display.
