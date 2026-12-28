# Using m4-monitor

## Build and install

On macOS, install Xcode Command Line Tools. On Linux, use Make and a C11 compiler with sanitizer and LTO support, such as GCC.

Run `./install.sh` from the repository root. It runs the tests with AddressSanitizer and UndefinedBehaviorSanitizer, builds the optimized binary, checks its version and installs it in `~/.local/bin`. Add that directory to your PATH or use the full path. Run `./uninstall.sh` to remove the binary. Set `M4_MONITOR_PREFIX` to the same custom binary directory for both scripts.

For local development, use `make test`, then `make` and `./build/m4-monitor`. Run `make clean` to remove build artifacts.

## Monitor or capture a snapshot

```sh
m4-monitor --compact --interval 1
m4-monitor --snapshot
m4-monitor --json
m4-monitor --diag --tui-no-net --tui-no-disk
m4-monitor --help
```

The dashboard adapts to terminal size. Press `c` to switch layouts, `Space` or `p` to pause or resume, `+` or `-` to change the interval, and `q` to exit. A short terminal can hide lower rows. An active SMART warning also appears in the header. Enlarge the window or use a text snapshot to check all available metrics.

Use `--theme light` or `--theme dark` to override automatic detection. SSH sessions default to ASCII. Force glyphs with `--unicode` or `--ascii`, or set `NO_COLOR=1` to disable color.

## Interpret the readings

- **Full view.** When supported and space permits, the existing panels also show process count, memory pressure, swap usage, link speeds, thermal state and Low Power Mode. Use `--snapshot` or `--json` for the full readings. Compact mode centers eight rows, including a dedicated SMART row. At 96 content columns it also shows memory and storage percentages.
- **Network units.** Ethernet link speed and Wi-Fi transmit rate are in bits per second (`link_speed_bps` in JSON). Traffic rates use bytes per second. The link rate does not measure actual throughput.
- **Sensor labels.** The asterisk marks unverified sensor assignments in Thermal and the private CLPC SoC power estimates. Treat these readings as indicative. Thermal State comes from NSProcessInfo, fan speed from SMC and disk temperature from SMART.
- **Timing.** The dashboard polls every 2 seconds by default (1–10 seconds). Thermal, fan and power readings have a minimum refresh interval of 6 seconds, SMART 60 seconds. A poll must reach the threshold before the reading changes. Graph labels estimate the window from its width and current interval. Startup, pauses and interval changes can affect the actual span.
- **Availability.** Hardware and OS support vary. Linux lacks the Apple sensor backends. Missing measurements generally appear as `--` in the terminal and `null` in JSON. AppleCLPC power breakdowns require the macOS 27 report IDs.
- **Memory and disk.** On macOS, used memory includes app, wired and compressed memory. Used storage equals total minus available space and includes APFS purgeable space, so it can differ from Finder.
- **Network and disk rates.** Rates need two readings. Long sampling gaps and sleep can reset the baseline. Network totals can be unavailable when an interface cannot be identified.
- **Diagnostics.** Use `--diag` to inspect sampler timings. Combine isolation flags to narrow down a slow sampler. Both `--tui-no-disk` and `--tui-no-gpu` also disable SMART. See `--help` for all flags.
