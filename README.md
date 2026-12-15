# ☆ sys-haze (HOS 16.0.0+)

[![platform](https://img.shields.io/badge/platform-Switch-898c8c?logo=C++.svg)](https://gbatemp.net/forums/nintendo-switch.283/?prefix_id=44)
[![language](https://img.shields.io/badge/language-C++-ba1632?logo=C++.svg)](https://github.com/topics/cpp)
[![GPLv2 License](https://img.shields.io/badge/license-GPLv2-189c11.svg)](https://www.gnu.org/licenses/old-licenses/gpl-2.0.en.html)
[![Latest Version](https://img.shields.io/github/v/release/ppkantorski/sys-haze?label=latest&color=blue)](https://github.com/ppkantorski/sys-haze/releases/latest)
[![GitHub Downloads](https://img.shields.io/github/downloads/ppkantorski/sys-haze/total?color=6f42c1)](https://github.com/ppkantorski/sys-haze/releases)
[![GitHub issues](https://img.shields.io/github/issues/ppkantorski/sys-haze?color=222222)](https://github.com/ppkantorski/sys-haze/issues)
[![GitHub stars](https://img.shields.io/github/stars/ppkantorski/sys-haze)](https://github.com/ppkantorski/sys-haze/stargazers)

**sys-haze** is an MTP responder that runs in the background on the Nintendo Switch and Switch 2. Plug the console into a PC over USB and its SD card shows up as a media device, with no app to open first.

It is based on [Haze](https://github.com/Atmosphere-NX/Atmosphere/tree/master/troposphere/haze), Atmosphère's MTP homebrew, by way of [sysHaze](https://github.com/masagrator/sysHaze), which turned it into a sysmodule. On Switch 2 it runs as a kaiHEN plugin.

---

## Features

- **Always connected:** starts at boot, so the SD card is there whenever the USB cable is plugged in.
- **Faster copies to the console:** USB keeps receiving while the SD card writes, so a transfer doesn't stall every time the card pauses. On Switch 2 it borrows up to 16 MB for the transfer and gives it back when the copy ends.
- **Files over 4 GB:** large files are stored as FAT concatenation files, so they copy in one piece.
- **File dates:** created and modified dates show up in the PC's file browser.
- **Custom partitions:** up to 8 SD card folders can be shown as their own storage (see [Custom Partitions](#custom-partitions)).
- **Fresh folder listings:** changes on the SD card show up on the PC without reconnecting.
- **Plays nicely with other USB homebrew:** the MTP session stops on its own when another app needs USB.
- **On and off:** can be turned on and off from [ovl-sysmodules](https://github.com/ppkantorski/ovl-sysmodules) in [Ultrahand](https://github.com/ppkantorski/Ultrahand-Overlay). Stop and Restart close the MTP session first.
- **Small footprint:** about 3.8 MB on Switch 1. On Switch 2 it sits at a 2 MB heap while idle.

---

## Installation

### Switch 1 (Atmosphere)

1. Download the latest `sys-haze-nx.zip` from [Releases](https://github.com/ppkantorski/sys-haze/releases/latest) and extract it to the root of your SD card.
    - It already has the right folder layout (`atmosphere/contents/0000000000000123/`).
2. Reboot your Switch. sys-haze starts with Atmosphère.
3. Plug in the USB cable. The SD card shows up on the PC.

> **Note:** sys-haze requires [Atmosphère](https://github.com/Atmosphere-NX/Atmosphere).

### Switch 2 (kaiHEN)

1. Download the latest `sys-haze-ounce.zip` from [Releases](https://github.com/ppkantorski/sys-haze/releases/latest) and extract it to the root of your SD card.
    - It already has the right folder layout (`kaihen/plugins/sys-haze.nso`).
    - Or copy just the plugin: put `sys-haze.nso` in `sdmc:/kaihen/plugins/`.
    - If you had the older `sysHaze.nso` there, delete it, or kaiHEN starts both.
2. Restart. kaiHEN starts it at boot, after HEN. `sdmc:/kaihen/plugin-status.txt` says whether it is running.
3. Plug in the USB cable. The storage shows up as "Nintendo Switch 2".

---

## Custom Partitions

To show folders as their own storage, create `sdmc:/config/sys-haze/config.ini`:

```ini
[Name]
Path=FolderPath
```

For example:

```ini
[FPSLocker]
Path=SaltySD/plugins/FPSLocker/patches

[Contents]
Path=atmosphere/contents
```

- Up to 8 entries are loaded.
- The file is read again on every new connection, so a change applies the next time the PC connects.
- The older `sdmc:/config/sysHaze/config.ini` is still read if the new one isn't there.

---

## File Layout

```
sdmc:/
├── atmosphere/
│   └── contents/
│       └── 0000000000000123/       ← sys-haze sysmodule (Switch 1)
│           ├── exefs.nsp           ← sysmodule binary
│           ├── toolbox.json        ← sysmodule info
│           └── flags/
│               └── boot2.flag      ← starts it at boot
├── kaihen/
│   └── plugins/
│       └── sys-haze.nso            ← sys-haze plugin (Switch 2)
└── config/
    └── sys-haze/
        ├── config.ini              ← optional: custom partitions
        ├── logging.flag            ← optional: turns on the transfer log
        └── log.txt                 ← transfer log (see below)
```

---

## Transfer Log

If a transfer fails, sys-haze can record what happened. Create an empty file at `sdmc:/config/sys-haze/logging.flag`, then restart sys-haze (or reboot). Everything is written to `sdmc:/config/sys-haze/log.txt`: USB transfers, every command and response by name, data phases, events and file errors. Each start of sys-haze begins with a `==== sys-haze <version> started ====` line, so a run that hung is still in the log after a reboot. The log is cleared at the next start once it has grown past 16 MB, and stops growing at 32 MB, so it can never fill the SD card. Delete `logging.flag` to turn logging off again.

---

## Building from Source

### Prerequisites

- [devkitPro](https://devkitpro.org) with `devkitA64` and `libnx` (Switch 1)
- The Switch 2 devkit, with `libounce` and `libkaihen` (Switch 2)

### 1. Clone

```sh
git clone https://github.com/ppkantorski/sys-haze.git
cd sys-haze
```

The Atmosphere-libs headers that Haze uses are included in `lib/Atmosphere-libs/libvapours/include`, so there is no submodule to fetch.

### 2. Build

```sh
export DEVKITPRO=/opt/devkitpro
make          # Switch 1 (same as make nx)
make ounce    # Switch 2
```

The Makefile uses all available CPU cores. The output is `sys-haze.nsp` (Switch 1) or `sys-haze.nso` (Switch 2), placed in `out/` with the SD card folder layout. Build one console at a time, since both write the same file names.

`make clean` cleans both. `make nx clean` or `make ounce clean` cleans just that one.

For Switch 2, the plugin needs `pluginServiceAcceptExit` from libkaihen. When `../kaihen-semver-sean` has been built (`make` there), its libkaihen is used. Otherwise the devkit's is used (`KAIHEN_LIB=` points to another).

### 3. Distribute (optional)

To make a zip that can be extracted straight to an SD card:

```sh
make nx sdout      # sys-haze-nx.zip (Switch 1)
make ounce sdout   # sys-haze-ounce.zip (Switch 2)
```

This zips the contents of `out/`. `make dist` does the same, and a plain `make sdout` makes `sys-haze-nx.zip`.

---

## Credits

- **[Atmosphère-NX](https://github.com/Atmosphere-NX)**:
    - [Haze](https://github.com/Atmosphere-NX/Atmosphere/tree/master/troposphere/haze) (the MTP responder)
- **[masagrator](https://github.com/masagrator)**:
    - [sysHaze](https://github.com/masagrator/sysHaze) (Haze as a sysmodule, custom partitions)
- **[ppkantorski](https://github.com/ppkantorski)**:
    - sys-haze (Switch 2 port, faster transfers, files over 4 GB, file dates)

---

## Contributing

Contributions are welcome. Open an [issue](https://github.com/ppkantorski/sys-haze/issues/new) or send a [pull request](https://github.com/ppkantorski/sys-haze/compare).

[![ko-fi](https://ko-fi.com/img/githubbutton_sm.svg)](https://ko-fi.com/X8X3VR194) [![sponsor](https://github.com/ppkantorski/ppkantorski/raw/refs/heads/main/.pics/sponsor-icon.png)](https://github.com/sponsors/ppkantorski)

---

## License

Licensed under [GPLv2](LICENSE).

Copyright © Atmosphère-NX

Copyright © 2026 masagrator

Copyright © 2026 ppkantorski
