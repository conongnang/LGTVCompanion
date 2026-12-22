# Linux port plan

Targets: **Bazzite** (desktop and Gaming Mode) and **CachyOS**, on KDE Plasma Wayland first, GNOME Wayland second.
Not targeted at first: X11, SteamOS, distributions without systemd.

**Status, December 2026:** phases 1 to 3 are implemented for Bazzite in `Linux/`, see [Linux.md](Linux.md). A basic settings window (Qt 6, part of phase 6) exists too. Idle, topology and CachyOS packaging are not. Differences from this plan: everything is stored in `/var/lib/lgtv-companion`, socket access is decided by file permissions instead of `SO_PEERCRED`, and the Windows build was not re-tested. Suspend, resume and screen-off were confirmed on hardware, shutdown and reboot are still to be tested. Items marked **[verify]** are assumptions.

## 1. Approach

Keep one repository and one webOS/event core, and add Linux next to Windows. Do not fork and strip.

- The valuable part is portable in design: `web_os_client.cpp`, `button_client.cpp`, `companion.cpp`, `event.cpp`, `preferences.cpp` and the command tables use Boost.Asio/Beast, OpenSSL and nlohmann-json. Windows leaks in through a limited set of calls (section 3).
- `Daemon.cpp`, `user_idle_mode.cpp`, the service `main.cpp`, both UIs, the updater and the installer are Windows-only. They get Linux counterparts, not `#ifdef`s.
- The Visual Studio solution and the MSI pipeline stay as they are. CMake is added for the core and the Linux targets.

### Earlier work

| Project | Use to us |
|---|---|
| [PR #367](https://github.com/JPersson77/LGTVCompanion/pull/367) (closed, unmerged, MIT) | Ports the common code: Unix-socket IPC, XDG paths, `getifaddrs` tools, smoke test. Reusable with attribution. It deleted all Windows code, was based on 5.6.0, and had no daemon, CLI or UI. |
| [Issue #81](https://github.com/JPersson77/LGTVCompanion/issues/81) (open) | The maintainer is open to a port, offered to explain the code, and prefers no external runtimes. |
| [LG Buddy](https://github.com/Staphylococcus/LG_Buddy), [lgpowercontrol](https://github.com/bassidus/lgpowercontrol) | Useful behavioural findings. Both are **GPL-3.0**: learn from them, never copy code into this MIT repository. |

Those tools already cover basic on/off/blank. What this port adds is multiple TVs, topology, streaming support, the full command set, the scripting API and a shared `config.json`. If basic on/off on one PC is all that is needed, lgpowercontrol does it today and reports testing on CachyOS and Bazzite.

## 2. Architecture

```
            system scope                               user session
 +--------------------------------+          +----------------------------+
 | lgtv-companiond (systemd unit) |  socket  | lgtv-companion-agent       |
 |  core: Companion + WebOsClient |<---------|  (systemd --user)          |
 |  logind: sleep/shutdown        |          |  idle, inhibitors, gamepad |
 |  DRM sysfs: display on/off,    |          |  streaming detection       |
 |             topology           |          +----------------------------+
 |  owns config + pairing keys    |<---------  lgtvcli, GUI, scripts
 +--------------------------------+
        ^
 NetworkManager pre-down hook (blocks until the TV is off)
```

**A system service, not only a user service.** PR #367 chose user-only. A system service is better here because it runs before login and during shutdown, works in Gaming Mode, and is required for the NetworkManager hook. It also matches the Windows design.

## 3. Windows to Linux mapping

### Core

| Windows today | Linux |
|---|---|
| Named pipe, UTF-16, null DACL (`ipc_v2.cpp`) | Unix socket `/run/lgtv-companion/control.sock`, newline-delimited UTF-8, access checked with `SO_PEERCRED` |
| `wstring`, `widen`/`narrow` | Kept at the Windows edge. `wchar_t` is 4 bytes on Linux, so it must never reach the wire or disk |
| `%ProgramData%\LGTV Companion` | `/etc/lgtv-companion/config.json` (root, 0600), `/var/lib/lgtv-companion` for topology state, journald plus the existing log file |
| `SetThreadExecutionState`, `Sleep` | logind delay inhibitor, `std::this_thread::sleep_for` |
| `NET_LUID` for NIC choice | New `NicName` key. `NicLuid` is ignored but preserved |
| `CreateIpNetEntry2` ARP override (`transient_arp.cpp`) | rtnetlink neighbour entry, needs `CAP_NET_ADMIN` |
| `WTSGetActiveConsoleSessionId` (`companion.cpp:797`) | logind `ActiveSession` of `seat0` |
| Toolhelp process list | `/proc` |
| `localtime_s`, `BYTE`, `DWORD`, `LPVOID` | Standard C++ types |

Small build traps already found: `Console.cpp:6` includes `console.h` but the file is `Console.h`; `companion.cpp:766` and `:776` contain non-UTF-8 bytes used as a placeholder token.

### Power events

| Event | Linux source |
|---|---|
| Shutdown or reboot | logind `PrepareForShutdownWithMetadata`, whose `type` is `power-off`, `reboot`, etc. (systemd 255+). This makes the localised restart-word dictionary unnecessary |
| Suspend, resume | logind `PrepareForSleep`, plus the NetworkManager hook below |
| Display on/off | `/sys/class/drm/*/dpms`, polled about once a second. KWin's `org_kde_kwin_dpms` as a fallback only, since its own description tells regular clients not to use it |
| Boot | The daemon reads display state at start and emits `DISPLAYON`. On Windows it is this event, not `BOOT`, that powers the TV on |
| Screensaver "dimmed" | Dropped, Windows-specific |

### User session

| Feature | Linux |
|---|---|
| Idle | `ext-idle-notify-v1` on KWin; `org.gnome.Mutter.IdleMonitor` on GNOME |
| Video wake lock | The normal idle notification respects inhibitors; `get_input_idle_notification` ignores them. KWin implements both, so the option picks which one to use |
| Gamepads | evdev, because compositor idle timers may not count them |
| Gaming Mode | gamescope's Wayland server has no idle protocol, so idle comes entirely from evdev |
| Topology | EDID, `status` and `enabled` in `/sys/class/drm`. `disconnected` maps to the existing "missing" state. The key is EDID-based, not `UniqueDeviceKey` |
| Fullscreen / foreground rules | No portable Wayland API. A KWin script on Plasma; unavailable elsewhere |
| Sunshine / Apollo | Use Sunshine's prep commands with the existing `-streaming_connect` / `-streaming_disconnect` first, log parsing later |
| RDP, NVIDIA GameStream, updater, ignored keys | Not ported at first. Updates come from the package |

## 4. Main risks

1. **Suspend races the network.** This is the make-or-break item. NetworkManager reacts to the same sleep signal and tears the link down; lgpowercontrol measured about 17 ms and found that holding our own inhibitor does not delay it. Design:
   - A `pre-down.d` hook asks the daemon to power off and waits for completion.
   - NetworkManager skips devices with wake-on-LAN enabled, so for those the daemon's own delay inhibitor is enough.
   - Both can fire for one suspend, so the daemon must treat them as one event.
   - lgpowercontrol still saw occasional failures with the hook. Wake-on-LAN on the PC's NIC is the more reliable setup, and setup should offer it.
2. **Time budget.** `dispatchEvent` waits up to 9 s on suspend, but logind's default limit is 5 s. The wait also uses `isBusy()`, a proxy. Replace it with an explicit "power-off finished" callback and stay under 5 s.
3. **DRM state differs by driver**, NVIDIA in particular **[verify]**.
4. **Topology feedback loop.** A TV that is powered off may drop HDMI, which changes the topology, which triggers another action **[verify per TV and GPU]**.
5. **Bazzite.** `/usr` is read-only and layering is a last resort. Install to `/usr/local` and `/etc`, which are writable, and restore SELinux labels. Never run the root service from `/home/linuxbrew`.
6. **TLS.** A system OpenSSL on Fedora applies crypto policies that could reject an older TV. A statically linked OpenSSL avoids this and matches upstream **[verify both]**.
7. **Config ownership.** The Windows UI writes `config.json` itself and restarts the service. On Linux the file is root-owned and holds pairing keys, so clients must go through new `get-config` / `set-config` messages.

## 5. Phases

Each phase ends in something usable and should be its own PR or small series.

### Phase 0: Prove the risky parts (small)
Throwaway scripts on real Bazzite and CachyOS machines, before any porting:
- Power the TV off from the `pre-down` hook, 20 suspends, with NIC wake-on-LAN on and off.
- Log `dpms`, `status` and `enabled` through screen-off, TV-off and TV-on, on AMD and NVIDIA, in Plasma and Gaming Mode.
- Connect to port 3001 with the system OpenSSL.

**Done when** suspend power-off works in at least 19 of 20 runs in a documented configuration. If not, revisit the design here.
Also propose this plan on issue #81 before sending code.

### Phase 1: Portable core (medium)
- Add CMake and a `Common/platform/` interface (paths, time, network, IPC, neighbour table) with Windows and Linux implementations.
- Clean the Windows types out of the core. Take what is useful from PR #367, rebased on current master.
- Move WOL and connection code that `Console.cpp` duplicates into the core.
- Add unit tests (command parsing, config round trip, magic packet, topology state) and a fake webOS server.
- Add Linux CI on pull requests. Current CI only runs on tags and manual dispatch.

**Done when** tests pass on Linux and the Windows solution still builds and behaves the same.

### Phase 2: CLI (small)
`lgtvcli` with the same commands and JSON output, plus `pair` and `add-device`.
Discovery uses SSDP, as the Windows scan relies on Windows' own device database.

**Done when** pairing, on, off, blank and HDMI switching work on a real TV.

### Phase 3: Daemon and power events, first public release (large)
- `lgtv-companiond`, logind, NetworkManager hook, DRM display state, sandboxed unit file.
- Installer tarball for Bazzite with clean uninstall; `PKGBUILD` for CachyOS.

**Done when** boot, shutdown, reboot (TV stays on), suspend, resume and screen-off all pass on both distributions, and the install survives a Bazzite image update.

### Phase 4: Idle and Gaming Mode (medium)
Session agent, idle and inhibitor support, gamepad activity, evdev fallback, `-idle` / `-unidle`.

**Done when** the TV blanks on idle, stays on during video and gamepad-only play, and wakes on input, in Plasma, GNOME and Gaming Mode.

### Phase 5: Topology and streaming (medium)
EDID matching, multi-TV topology, Sunshine integration, KWin fullscreen/foreground rules.

### Phase 6: GUI (large)
Qt 6, talking only to the daemon socket. Shipping it as a Flatpak keeps the Qt dependency off the host while the daemon stays a small native install **[verify socket access from the sandbox]**. WinUI stays the Windows UI.

## 6. Decisions needed

| # | Question | Recommendation |
|---|---|---|
| 1 | Upstream or fork? | Upstream, in small PRs, after agreement on #81. Phases 1 and 2 are useful either way |
| 2 | GUI in the first release? | No. Release at Phase 3 with the CLI |
| 3 | GUI toolkit? | Qt 6. The maintainer earlier leaned towards Avalonia over Qt, so ask |
| 4 | GNOME at Phase 3? | Power events yes, idle in Phase 4 |

## 7. Test matrix

| | Bazzite KDE | Bazzite Gaming Mode | CachyOS KDE | GNOME |
|---|---|---|---|---|
| AMD | required | required | required | Phase 4 |
| NVIDIA | required | best effort | required | best effort |

Each with wired and Wi-Fi, and NIC wake-on-LAN on and off. A VM covers builds, IPC and packaging, but not suspend, DRM or HDMI behaviour.

## References

- [logind D-Bus API](https://github.com/systemd/systemd/blob/main/man/org.freedesktop.login1.xml), [inhibitor locks](https://systemd.io/INHIBITOR_LOCKS), [logind.conf](https://man.archlinux.org/man/logind.conf.5)
- [ext-idle-notify-v1](https://wayland.app/protocols/ext-idle-notify-v1), [KWin implementation](https://github.com/KDE/kwin/blob/master/src/wayland/idlenotify_v1.cpp), [KDE DPMS protocol](https://github.com/KDE/plasma-wayland-protocols/blob/master/src/protocols/dpms.xml)
- [gamescope Wayland server](https://github.com/ValveSoftware/gamescope/blob/master/src/wlserver.cpp)
- [NetworkManager sleep handling](https://github.com/NetworkManager/NetworkManager/blob/main/src/core/nm-manager.c) (`do_sleep_wake`)
- [Bazzite: rpm-ostree](https://docs.bazzite.gg/Installing_and_Managing_Software/rpm-ostree/)
