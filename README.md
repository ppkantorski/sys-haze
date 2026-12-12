# sys-haze

Haze homebrew edited to run as sysmodule. Just plug USB and it's connected as MTP.

## Switch 2 (kaiHEN)

On Switch 2, sys-haze is a kaiHEN plugin. Copy `sys-haze.nso` to `sdmc:/kaihen/plugins/`
and restart. kaiHEN starts it at boot, after HEN. `sdmc:/kaihen/plugin-status.txt` says whether it
is running. Stop and Restart (ovl-sysmodules, Ultrahand) close the MTP session first. The
storage shows up as "Nintendo Switch 2".

## Building

`make nx` needs devkitPro's libnx; `make ounce` needs the Switch 2 devkit (ounce-devkit: libounce and libkaihen).

```sh
make nx          # the Switch 1 sysmodule (sys-haze.nsp); plain make does the same
make ounce       # the Switch 2 kaiHEN plugin (sys-haze.nso)
make nx dist     # out/ zipped as sys-haze.zip (make sdout does the same)
make clean       # both consoles (make nx clean / make ounce clean: just that one)
```

The Makefile uses all available CPU cores. Each build lays its files out in `out/` as they go on the
SD card: `out/atmosphere/contents/0000000000000123/` (Switch 1) or `out/kaihen/plugins/` (Switch 2).
Build one console at a time: both write the same file names.

The plugin needs `pluginServiceAcceptExit` from libkaihen. When `../kaihen-semver-sean`
has been built (`make` there), its libkaihen is used; otherwise the devkit's
(`KAIHEN_LIB=` names another).

`lib/Atmosphere-libs/libvapours/include` holds the Atmosphere-libs headers that Haze uses
(a copy, in place of the git submodule).

Original homebrew source code:<br>
https://github.com/Atmosphere-NX/Atmosphere/tree/master/troposphere/haze

Requires about 3.8MB of RAM on Switch 1 (the extra 1.5MB lets USB keep receiving while the SD card writes). It doesn't conflict with other homebrew using USB, it will stop MTP session automatically. 

You can turn it off and on with Sysmodules overlay.<br>
https://github.com/ppkantorski/ovl-sysmodules/releases

If you want to add custom paths as partitions, create `config.ini` in `sdmc:/config/sys-haze/` (the older `sdmc:/config/sysHaze/` still works) and write there
```ini
[Name]
Path=FolderPath
```

f.e.
```ini
[FPSLocker]
Path=SaltySD/plugins/FPSLocker/patches

[Contents]
Path=atmosphere/contents
```

Max 8 entries is allowed.

# Other

Used Claude to fix an issue with clients caching constantly folders that were visited in current session
