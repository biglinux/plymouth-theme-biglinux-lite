# BigLinux Lite: a Plymouth theme drawn in C

A native Plymouth plugin: no PNG sequence and no script interpreter. The logo
is vector art (curves compiled into the code) and everything else is computed
on the fly. Only the area that changes is redrawn, at 30 frames per second.

![Demo: the logo forms from particles, boot messages scroll below it and the disk passphrase is typed](docs/demo.webp)

Recorded on Plymouth itself, with its X11 renderer in a virtual machine.

## What it shows

- Intro: particles from both sides form the logo (boot only).
- Waiting: two orbiting arcs and a shine crossing the logo.
- Real boot progress bar, with a percentage during updates.
- Disk passphrase (LUKS) and questions, with a Caps Lock indicator.
- The last boot messages (`display-message`).

## Build, test and install

```sh
make                      # needs plymouth, gcc, make and pkgconf
sudo make install
sudo ./tools/test.sh      # test window, no reboot
sudo systemctl enable biglinux-lite-show-log.service   # boot messages
sudo plymouth-set-default-theme -R biglinux-lite
```

The `plymouth` hook must be in `/etc/mkinitcpio.conf`, as it is on BigLinux.
To go back to the previous theme: `sudo plymouth-set-default-theme -R biglinux`.

The plugin is compiled against the installed Plymouth API. Rebuild the package
after a Plymouth update.

## Settings

In `biglinux-lite.plymouth`: `Font` and `MessageLines` (0 hides the messages).
Sizes, colors and timings are at the top of `src/render.c`.

## Development

| Command        | Effect                                               |
|----------------|------------------------------------------------------|
| `make preview` | writes `build/preview.mp4` without Plymouth (ffmpeg) |
| `make bench`   | measures the drawing time per frame                  |
| `make logo`    | rebuilds `src/logo_data.h` from `assets/*.svg`       |

`src/render.c` does not depend on Plymouth; `src/plugin.c` connects the two.

## Packaging

`pkgbuild/PKGBUILD` builds `plymouth-theme-biglinux-lite` (x86_64 and aarch64)
from this repository. Installing the package makes this the boot theme and
enables `biglinux-lite-show-log.service`, which shows systemd's messages.

Reaching Plasma Login Manager without the console showing also needs a
`plasma-login-manager-theme-biglinux` with splash support.

## Checks

`make` must compile without warnings. `systemd-exposure.json` pins the exposure
score of `biglinux-lite-show-log.service`:

```sh
systemd-analyze security --offline=yes system/biglinux-lite-show-log.service
```

The service runs as root because `plymouthd` only listens to root.
