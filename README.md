# BOT-29 Telemetry Kit lite

A small terminal HUD for a Linux machine. It shows CPU (total and per core),
memory and swap, disks, network rates and temperatures, read straight from
`/proc` and `/sys`. It is written in plain C99, uses only ANSI escape codes,
and needs no libraries beyond the C library and libm. It does not need root.

![BOT-29 lite demo](docs/demo.gif)

The GIF and screenshots were made in `--demo` mode. Everything shown is invented:
the host is `demo-node-01`, and no real machine data is shown.

A pro pack may follow.

## Features

- Total and per-core CPU usage, load averages and CPU history.
- RAM and swap usage, with RAM history.
- Disk usage, network receive and transmit rates, and temperature sensors.
- Responsive layouts from 80x22 to a three-column layout at 160 columns and wider.
- 24-bit, 256-colour, 16-colour and no-colour output, with an ASCII fallback.
- Repeatable demo data for demonstrations and screenshots.

## Screenshots

### 120x40

![BOT-29 lite at 120x40, demo data](docs/screenshots/bot29-120x40.png)

### 80x22

![BOT-29 lite at 80x22, demo data](docs/screenshots/bot29-80x22.png)

### 160x48

![BOT-29 lite at 160x48, demo data](docs/screenshots/bot29-160x48.png)

## Build

You need a C compiler (`cc`, gcc or clang) and `make`.

```sh
make            # builds ./bot29
make clean      # removes the binary and object files
```

The Makefile always adds `-std=c99 -Wall -Wextra -pedantic`. To build by hand:

```sh
cc -std=c99 -Wall -Wextra -pedantic -D_POSIX_C_SOURCE=200809L -D_DEFAULT_SOURCE \
   -O2 -o bot29 src/main.c src/collect.c src/demo.c src/render.c -lm
```

Linux only: it reads Linux `/proc` and `/sys` files.

## Usage

```sh
./bot29                      # live view of this machine, refresh every 1 s
./bot29 -i 0.5               # refresh every 0.5 s (0.1 to 60)
./bot29 --demo               # invented, animated demo data
./bot29 --demo --once        # print one frame and exit (handy for scripts/tests)
./bot29 --ascii              # plain ASCII instead of box-drawing characters
./bot29 --color=never        # no colours (NO_COLOR is also respected)
```

| Option | Meaning |
| --- | --- |
| `-i, --interval SEC` | Refresh interval in seconds, 0.1 to 60 (default 1). `--interval=SEC` also works. |
| `--demo` | Show invented demo data only. Nothing is read from the host, the host name is `demo-node-01`, and the clock starts at a fixed made-up time. Safe for screenshots. |
| `--host ALIAS` | Display alias for the host in live mode (default `localhost`). Control and escape bytes are stripped; capped at 32 chars. Wins over `--show-hostname`. |
| `--show-hostname` | Opt in to showing the real system hostname in live mode. |
| `--once` | Draw one frame and exit. No alternate screen. Live mode takes two samples 250 ms apart so CPU and network rates have something to compare. |
| `--ascii` | Replace box-drawing and block characters with ASCII. |
| `--color MODE` | `auto` (default: colour only on a terminal, and not if `NO_COLOR` is set), `always`, `never`. |
| `--colors DEPTH` | Colour depth: `16`, `256` or `truecolor`. Default: detected from `COLORTERM` and `TERM`. |
| `-h, --help` | Show help. |
| `-V, --version` | Show version. |

With `--once`, the size comes from the terminal. When output is redirected, set
`COLUMNS` and `LINES` (defaults 100 and 30), for example
`COLUMNS=120 LINES=40 ./bot29 --demo --once`.

## Keys

| Key | Action |
| --- | --- |
| `q`, Ctrl-C | Quit. |
| `p` | Toggle low-power mode (refresh every 5 seconds). |
| `+` / `-` | Adjust the refresh interval. |
| `a` | Toggle ASCII mode. |

The terminal is restored (normal screen, cursor visible, echo on) on quit,
on SIGINT/SIGTERM/SIGHUP, and on normal exit.

## Requirements

- Linux with `/proc` and `/sys`.
- A UTF-8 terminal for the Unicode box-drawing and block characters. No special
  font is required. Use `--ascii`, or press `a`, for a terminal without UTF-8.
- A terminal of at least 80x22. If it is smaller, a centred message
  "terminal too small (need 80x22)" is shown instead of the HUD, and the program
  keeps running. When the window is resized to 80x22 or larger, the HUD comes back.

## Privacy

- In live mode, the real hostname is hidden by default: the HUD shows `localhost`.
  Use `--host ALIAS` to display a name of your choice, or `--show-hostname` to
  show the real hostname.
- The program makes **no network access at all**: no connections, no listening
  ports, no DNS lookups, no telemetry and no update checks.
- The live HUD still shows other system details, such as mount points and
  network interface names. Use `--demo` when making images to share.

## What each panel reads

| Panel | Source | Notes |
| --- | --- | --- |
| CPU | `/proc/stat` | Usage is the change in busy ticks divided by the change in total ticks between two refreshes. Idle includes iowait. Total plus one bar per core (up to 128). |
| Memory | `/proc/meminfo` | Used = MemTotal - MemAvailable. Swap = SwapTotal - SwapFree. |
| Disk | `/proc/self/mounts` + `statvfs()` | Pseudo filesystems (proc, sysfs, tmpfs, cgroup, devpts, squashfs and similar) are skipped, as are duplicate mount points. Percent is calculated like `df`: used / (used + available). Up to 16 mounts. |
| Network | `/proc/net/dev` | Receive and transmit bytes per second per interface, loopback excluded. Up to 16 interfaces. The bars are scaled to the busiest interface (at least 1 MiB/s). |
| Temperatures | `/sys/class/thermal/thermal_zone*` and `/sys/class/hwmon/hwmon*/temp*_input` | Values are millidegrees. If the machine has no sensors, the panel says so instead of failing. Up to 16 sensors. |

Alert colours: red is used only when a threshold is crossed: CPU 90%, memory
90%, disk 90%, temperature 80 C.

The first live frame shows 0% CPU and 0 B/s network, because rates need two
samples.

## Limitations

- Linux only.
- One machine per screen.
- Needs a UTF-8 terminal for the box-drawing look; use `--ascii` otherwise.
- Colour depth is detected: 24-bit when `COLORTERM` is `truecolor` or `24bit`,
  otherwise 256 colours when `TERM` contains `256color`, otherwise 16 colours.
  `--colors 16|256|truecolor` overrides the detection. An invalid value exits
  with status 2.
- Disk usage needs permission to `statvfs` the mount point; mounts that fail
  are skipped.
- Network and CPU counters are read as 64-bit values; if a counter decreases (interface reset or virtual NIC recreate), the rate for that interval is reported as 0.
- Container hosts may show the host's CPU and network, depending on what the
  container runtime exposes in `/proc`.

## Tested and untested

Version 0.2.1 was rebuilt with GCC and Clang, and its demo, sanitizer, counter and Valgrind checks were repeated.
The remaining checks below were run on version 0.2.0:

- **Tested:** GCC and Clang builds with `-std=c99 -Wall -Wextra -pedantic -Werror`,
  and the counter regression test.
- **Tested:** live mode as a non-root user. The required `/proc` files were
  readable, and disk usage worked for mount points the user could access.
- **Tested:** emulated Linux pseudo-terminals at 60x20, 80x22, 100x30, 120x40
  and 160x48, checking escape sequences, keys and terminal restoration.
  Output was also rendered as an asciicast recording with agg 1.9.0 and as
  PNG images, using DejaVu Sans Mono. An earlier round captured output with
  `script`.
- **Tested:** aarch64 cross-compilation with aarch64-linux-gnu-gcc and execution
  under QEMU 10.0.13. Demo output matched x86_64 byte for byte, and live mode ran.
- **Tested:** strace 6.13 showed no network system calls and no opening of DNS
  configuration files in live mode.
- **Tested:** Valgrind 3.24.0 reported no memory errors or leaks in demo and live runs.
- **Tested:** hostname hiding, `--show-hostname` and `--host` precedence, on x86_64
  and on aarch64 under QEMU.

Untested:

- **Untested:** real GUI terminal emulators: GNOME Terminal, Konsole, kitty,
  alacritty, foot, xterm, Windows Terminal over SSH, macOS Terminal and iTerm2.
- **Untested:** hardware temperature sensors, because the test machine exposed none.
- **Untested:** 32-bit ARM (armv7), real Raspberry Pi and other ARM hardware,
  and Valgrind on aarch64.

Only source code is distributed.

## Tests

```sh
cc -std=c99 -Wall -Wextra -pedantic -Werror -O2 \
   -D_POSIX_C_SOURCE=200809L -D_DEFAULT_SOURCE \
   tests/test_counters.c -o tests/test_counters -lm
./tests/test_counters
make clean
rm -f tests/test_counters
```

## Security and changes

See [SECURITY.md](SECURITY.md) to report a vulnerability, and
[CHANGELOG.md](CHANGELOG.md) for the version history.

## Licence

MIT. See [LICENSE](LICENSE). Copyright (c) 2026 Stuart McBride.
