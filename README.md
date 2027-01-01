# kimtop

A lightweight, zero-dependency **C11** system monitor, hardware telemetry dashboard, and interactive task manager built for both **KimSystem** (Arch Linux ARM64 on Android PRoot) and **standard Arch Linux (`x86_64` / `x86` / `aarch64`)**.

`kimtop` auto-detects its runtime environment at startup:
- **On KimSystem (Android PRoot)**: Bypasses PRoot's static `/proc/stat` & `/proc/uptime` using live per-PID CPU% deltas, big.LITTLE `cpufreq` + `time_in_state`, Adreno KGSL GPU telemetry, SoC thermal zones, `CLOCK_BOOTTIME`, and the native `127.0.0.1:48292` Android IPC bridge (Battery, WakeLock, JobScheduler, Audio/Mic/Camera/SMS, Notifications).
- **On Standard Arch Linux (`x86_64` / `x86` / `aarch64`)**: Automatically unlocks live kernel `/proc/stat` per-core CPU% (up to 64 cores), `/proc/loadavg`, `/sys/class/hwmon` (`coretemp`, `k10temp`, `amdgpu`, `nvme`), DRM GPU backends (`amdgpu` with VRAM, Intel `i915`/`xe`, NVIDIA DRM), `/proc/net/dev` live network throughput, `/proc/diskstats` disk I/O, and `/sys/class/power_supply/BAT*` laptop battery.

## Key Features

- **Pure C11, Zero External Libraries**: Links only against `libc`, `libpthread`, and `libm` (~110 KB binary, ~2.2 MB RSS, double-buffered synchronized 24-bit TrueColor ANSI output).
- **4 Interactive Views** (`1`–`4`, `Tab`, or mouse/touch click):
  1. **`1:Tasks`** — Adaptive `btop`/`htop` dashboard + filterable, sortable process manager with tree view (`t`), `[CORE]`/`[AUTO]`/`[SYS]`/`[APP]` badges, inspector modal (`Enter`), and safe signal/renice controls.
  2. **`2:Jobs`** — Live Android `JobScheduler` + `~/Automation/*/automation.json` controller with Pause (`p`), Resume (`r`), Force-Run (`x`), and scrollable Log Tail (`l` / `Enter`).
  3. **`3:Hardware`** — Up to 64-core CPU bars (auto 2-column for >8 cores), multi-vendor GPU telemetry, power & storage, and combined `thermal_zone` + `hwmon` sensor matrix.
  4. **`4:Bridge` / `4:System`** — KimSystem `:48292` IPC bridge & Notification Center on Android, or Linux OS/CPU/Disk I/O & live `/proc/net/dev` interface monitor on desktop/server Linux.
- **Responsive Mobile + Desktop Layouts**: Automatically adapts across narrow portrait terminals (`<78` cols), split-screen (`78–117`), and wide dashboards (`≥118`), with SGR 1006 mouse/touch support and 5 built-in themes (`cyber`, `catppuccin`, `dracula`, `nord`, `mono`).
- **Scriptable CLI Modes**: `kimtop --once` for instant snapshots and `kimtop --json` for automation pipelines.

## Build & Install

### Arch Linux (`x86_64` / `i686` / `aarch64`) — Recommended via `makepkg`

```bash
git clone https://github.com/eliakimrosil/kimtop.git
cd kimtop/arch
makepkg -si
```

Or directly from the standalone `PKGBUILD`:

```bash
mkdir kimtop-pkg && cd kimtop-pkg
curl -LO https://raw.githubusercontent.com/eliakimrosil/kimtop/main/arch/PKGBUILD
makepkg -si
```

Uninstall cleanly anytime via pacman: `sudo pacman -R kimtop`.

### Debian / Ubuntu (`amd64` / `i386` / `arm64`) — Native `.deb` Package

One-command build & install (needs only `build-essential` + `git`, no extra packaging tools):

```bash
sudo apt update && sudo apt install -y build-essential git
git clone https://github.com/eliakimrosil/kimtop.git
cd kimtop
./deb/build-deb.sh --install
```

*(Standard Debian packaging files are also included in `debian/` if you prefer `dpkg-buildpackage -us -uc -b`.)*

Uninstall cleanly anytime via apt: `sudo apt remove kimtop`.

### KimSystem (Android PRoot) or Generic Linux

```bash
git clone https://github.com/eliakimrosil/kimtop.git && cd kimtop
./install.sh
```

## Usage

```bash
kimtop                     # Interactive TUI (Tasks view, KimSystem Cyber theme)
kimtop -v jobs             # Open directly in Automations & Jobs view
kimtop -v hw -t dracula    # Hardware & Thermals view with Dracula theme
kimtop -i 0.5              # Faster 0.5s refresh interval
kimtop --once              # One-shot summary snapshot
kimtop --json              # Machine-readable JSON telemetry
```
