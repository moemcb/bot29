# Changelog

All notable changes to BOT-29 Telemetry Kit lite are recorded here.
The format follows Keep a Changelog (https://keepachangelog.com/en/1.1.0/).

## [Unreleased]

No changes yet.

## [0.2.1] - 2026-12-30

### Changed

- Privacy: demo mode now uses generic disk mount points (/, /data, /var, /home), generic disk sizes, eth0 and eth1 network interfaces, and rounded network totals.
- Re-recorded docs/demo.gif from the 0.2.1 lite binary.

## [0.2.0] - 2026-12-30

- Full HUD visual redesign (S/M/L/XL 3-column responsive layouts, thin-track eighth-block bars, lower-half bars, vertical core meters at 80x22, CPU/RAM/Network history graphs).
- New deterministic demo data model; CPU no longer pins at 100%.
- Added interactive keys: `p` (low-power 5s), `+`/`-` (refresh), `a` (ASCII mode), alongside `q`/Ctrl-C.
- Privacy default: live mode shows `localhost` unless `--host ALIAS` or `--show-hostname` is given (`--host` wins and strips control/escape bytes).
- Updated `docs/demo.gif` from the 0.2.0 C binary.

## [0.1.2] - 2026-12-30

### Fixed

- `collect_net`: if a receive or transmit counter decreases, that interval's rate is 0. Each direction is checked separately.
- `cpu_pct`: if CPU counters decrease, usage is 0 for that interval.
- The `names` buffer in `collect_net` is zero-initialised.

### Added

- `tests/test_counters.c`, a regression test for counter resets.

### Changed

- `docs/demo.cast` is excluded from release tarballs. `docs/demo.gif` is still included.

## [0.1.1] - 2026-12-30

### Added

- Automatic colour-depth detection (truecolor, 256 or 16 colours) and a `--colors 16|256|truecolor` override.
- 256-colour and 16-colour palettes for the lite look. Red is still used only for alerts.

## [0.1.0] - 2026-12-30

### Added

- Terminal HUD for CPU (total and per core), memory, disk, network and temperatures.
- `--demo`, `--once`, `--interval`, `--ascii`, `--color`, `--help`, `--version`.
- Alternate screen, resize handling, and terminal restore on exit, SIGINT, SIGTERM and SIGHUP.
- Demo GIF in `docs/demo.gif`.

### Changed

- Below 80x22 the HUD now shows a centred "terminal too small (need 80x22)" message and returns to the HUD when the window is enlarged.
