# ☆ sys-haze (HOS 16.0.0+)

[![platform](https://img.shields.io/badge/platform-Switch%201%20%7C%202-898c8c?logo=C++.svg)](https://gbatemp.net/forums/nintendo-switch.283/?prefix_id=44)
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
- **Faster copies to the console:** USB keeps receiving while the SD card writes, so a transfer doesn't stall every time the card pauses. On Switch 2 it borrows up to 16 MB for the transfer and gives it back when the copy ends (adjustable, see [Settings](#settings)).
- **Faster copies from the console:** the SD card reads the next part of a file while USB sends the last one. For files over 2 MB, with up to 8 MB borrowed the same way.
- **Files over 4 GB:** large files are stored as FAT concatenation files, so they copy in one piece.
- **File dates:** created and modified dates show up in the PC's file browser.
- **Notifications:** with [Ultrahand](https://github.com/ppkantorski/Ultrahand-Overlay), a notification when a host connects or disconnects, and one when a batch of transfers starts and one when it finishes, however many files it holds.
- **Custom partitions:** up to 8 SD card folders can be shown as their own storage (see [Custom Partitions](#custom-partitions)).
- **Fresh folder listings:** changes on the SD card show up on the PC without reconnecting.
- **Plays nicely with other USB homebrew:** the MTP session stops on its own when another app needs USB.
- **On and off:** can be turned on and off from [ovl-sysmodules](https://github.com/ppkantorski/ovl-sysmodules) in [Ultrahand](https://github.com/ppkantorski/Ultrahand-Overlay). Stop and Restart close the MTP session first.
- **Small footprint:** about 3.8 MB on Switch 1. On Switch 2 it sits at a 2 MB heap while idle.

---

## Installation

### Switch 1

1. Download the latest `sys-haze-nx.zip` from [Releases](https://github.com/ppkantorski/sys-haze/releases/latest) and extract it to the root of your SD card.
    - It already has the right folder layout (`atmosphere/contents/0000000000000123/`).
2. Reboot your Switch. sys-haze starts with Atmosphère.
3. Plug in the USB cable. The SD card shows up on the PC.

> **Note:** sys-haze requires [Atmosphère](https://github.com/Atmosphere-NX/Atmosphere).

### Switch 2 (kaiHEN)

1. Download the latest `sys-haze-ounce.zip` from [Releases](https://github.com/ppkantorski/sys-haze/releases/latest) and extract it to the root of your SD card.
    - It already has the right folder layout (`kaihen/plugins/sys-haze/sys-haze.nso`).
    - Or copy just the plugin: put `sys-haze.nso` in `sdmc:/kaihen/plugins/` (kaiHEN moves it into its folder at boot).
    - If you had the older `sysHaze.nso` there, delete it, or kaiHEN starts both.
2. Restart. kaiHEN starts it at boot, after HEN. `sdmc:/kaihen/plugin-status.txt` says whether it is running.
3. Plug in the USB cable. The storage shows up as "Nintendo Switch 2".

> **Note:** sys-haze requires [kaiHEN](https://github.com/ouncebrew/kaihen) v1.0.0 or newer.
---

## Settings

sys-haze creates `sdmc:/config/sys-haze/config.ini` the first time it starts. Its `[sys-haze]` section holds the settings:

```ini
[sys-haze]
upload_buffer_mb=16
notifications=true
skip_host_metadata=true
```

- `upload_buffer_mb`: memory borrowed while receiving a file, so the transfer keeps going while the SD card writes. `0`, `2`, `4`, `8` or `16` (a larger value counts as `16`); it is given back as soon as each file is done, and sys-haze never borrows so much that less than 8 MB of system memory stays free. A larger buffer lets files up to its size arrive at full USB speed and rides out longer card stalls; once a file is larger than the buffer, the SD card's write speed sets the pace. `0` borrows nothing. Sending a file to the computer uses the same setting, up to 8 MB.
- `notifications`: `true` or `false`. Notifications need Ultrahand, are titled "sys-haze", carry the time they were posted, and are in Ultrahand's language (English, German, Spanish, French, Italian, Japanese, Korean, Dutch, Polish, Portuguese, Russian, Ukrainian, and Simplified and Traditional Chinese). Copies are grouped: while files move, one silent notification shows the progress (the speed, and for a large file its percentage, size and time left; for many files their count and size so far), updated in place about twice a second (Ultrahand 2.x with "update" support; an older Ultrahand shows the first report only). It stays up while the copy runs, also across overlays, until dismissed. Long names scroll on their line. The batch ends with the same notification turning into a summary (files and size each way, how long it took, the approximate average speed (`113 MB/s`), and any failures), which then times out with the sound, about 2 seconds after the last file ends (4 if the computer stops in the middle of one), or when the host disconnects. Sizes are shown to 4 significant figures. Deletions and renames from the computer get one silent notification per group (the name when there is one, else the count); a file the computer deletes only to write it again (an overwrite) is not counted.
- Files of 4 GiB or more: sys-haze supports MTP's SendObjectPropList, which gives a file's size in 64 bits, so hosts that use it (libmtp-based apps, Windows) show percentage and time left for these too. A host that sends only SendObjectInfo gives no size for them (MTP's 32-bit field), so they show size so far and speed.
- `skip_host_metadata`: `true` (default) or `false`. Desktop metadata that a computer copies along with a folder is removed again about two seconds after it arrives, once the host is done with it: macOS `.DS_Store`, `._name` (AppleDouble), `.localized`, `.apdisk`, `.VolumeIcon.icns`, `Icon\r`, and Windows `Thumbs.db`, `ehthumbs.db` and `desktop.ini`. The copy itself goes through as usual, so the computer shows no error. Only files new to the card are removed (one already there is left alone), and every other hidden file (`.gitignore`, `.keep`, ...) is kept. Metadata files don't count toward the notification's file count.

Changes apply right away, also while a PC stays connected: sys-haze reads the file again where a setting is used (when a file arrives or a notification is due, at most once a second), so nothing is polled while the connection is idle.

### Overlay

`sys-haze-overlay.ovl` (in `switch/.overlays/`, needs Ultrahand or Tesla) shows the system memory free and controls everything above without editing files:

- **Module** (shows the SD card's link and file system, such as `DDR200` or `SDR104` on Switch 1 and `Express`, `SDR104` or `microSD` on Switch 2, then `exFAT` or `FAT32`).
- **sys-haze**: starts or stops the module. **Start at Boot**: Switch 1 its `boot2.flag`, Switch 2 its plugin setting.
- **Transfers** (shows the USB link): **Upload Buffer** (only sizes that fit in the memory free, less the 8 MB that always stays free, are offered), **Notifications** (turning it on shows a "Notifications Enabled" notification) and **Exclude Metadata**. These apply at once, also while a PC stays connected.
- **Diagnostics**: **Transfer Log**, which applies the next time a PC connects, and **Delete Log** (shows the log's size).

The overlay follows Ultrahand's language (`sdmc:/config/sys-haze/lang/`); it has the same version as the module.

---

## Custom Partitions

To show folders as their own storage, add a section for each to `sdmc:/config/sys-haze/config.ini`:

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
│       └── sys-haze/
│           └── sys-haze.nso        ← sys-haze plugin (Switch 2)
├── switch/
│   └── .overlays/
│       └── sys-haze-overlay.ovl    ← the overlay (both consoles)
└── config/
    └── sys-haze/
        ├── lang/                   ← the overlay's translations
        ├── config.ini              ← settings and custom partitions (created automatically)
        ├── logging.flag            ← optional: turns on the transfer log
        └── log.txt                 ← transfer log (see below)
```

---

## Transfer Log

If a transfer fails, sys-haze can record what happened. Turn on **Transfer Log** in the overlay, or create an empty file at `sdmc:/config/sys-haze/logging.flag`; it takes effect the next time a PC connects. Everything is written to `sdmc:/config/sys-haze/log.txt`: USB transfers, every command and response by name, data phases, events and file errors. Each start of sys-haze begins with a `==== sys-haze <version> started ====` line, so a run that hung is still in the log after a reboot. The log is cleared at the next start once it has grown past 16 MB, and stops growing at 32 MB, so it can never fill the SD card. Turn it off again (or delete `logging.flag`) and it stops at the next connection. Logging writes to the card only every half second during a copy, so it barely slows transfers.

---

## Building from Source

### Prerequisites

- [devkitPro](https://devkitpro.org) with `devkitA64` and `libnx` (Switch 1)
- The Switch 2 devkit, with `libounce` and `libkaihen` (Switch 2)

### 1. Clone

```sh
git clone --recursive https://github.com/ppkantorski/sys-haze.git
cd sys-haze
```

`--recursive` also fetches the two submodules: `lib/Atmosphere-libs` (the headers that Haze uses) and `overlay/lib/libultrahand`. In a clone made without it, run `git submodule update --init --recursive`.

### 2. Build

```sh
export DEVKITPRO=/opt/devkitpro
make          # Switch 1 (same as make nx)
make ounce    # Switch 2
```

The Makefile uses all available CPU cores. The output is `sys-haze.nsp` (Switch 1) or `sys-haze.nso` (Switch 2) and `overlay/sys-haze-overlay.ovl`, placed in `out/` with the SD card folder layout. The overlay is a libultrahand project of its own (`overlay/`, with libultrahand in `overlay/lib/libultrahand`) and takes its version from this Makefile's `APP_VERSION`. Build one console at a time, since both write the same file names.

`make clean` cleans both. `make nx clean` or `make ounce clean` cleans just that one.

For Switch 2, the plugin needs `pluginServiceAcceptExit` from libkaihen. When `../kaihen-pr84-multicore` has been built (`make` there), its libkaihen is used. Otherwise the devkit's is used (`KAIHEN_LIB=` points to another).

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
