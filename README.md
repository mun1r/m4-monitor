# m4-monitor

Lightweight CLI/TUI system monitor for Apple Silicon (Mac mini M4), written in **pure C11** (`1.0.2`) with zero external dependencies, zero dynamic allocations per TUI frame, row-diff rendering, and LTO + dead-code stripping (`-O2 -flto`, `-mcpu=apple-m4` when built on an M4).

No `sudo` required.

## Features

- **CPU**: total utilization, Performance / Efficiency cluster averages, load average (`1m 5m 15m`), **Processes** count (`KERN_PROC_ALL` enumeration — complete, unlike `proc_listallpids`), and per-core usage mapped authoritatively from `IODeviceTree:/cpus` (`logical-cpu-id` + `cluster-type`) + `PROCESSOR_BASIC_INFO`. Thread total is not shown: no complete unprivileged source exists (`proc_pidinfo` fails for other users' processes), so a partial sum is never presented as a total (`threads: null` in JSON)
- **GPU**: `IOAccelerator` device utilization, `Renderer %` / `Tiler %`, and `In use system memory`
- **Memory**: Activity Monitor formula (`App Memory + Wired Memory + Compressed`) plus `Cached Files`, **Swap Used** (`vm.swapusage`), and **Memory Pressure** (`kern.memorystatus_vm_pressure_level`: Normal/Warning/Critical)
- **Network**: 64-bit `NET_RT_IFLIST2`, simultaneous Ethernet + Wi-Fi interface/IPv4/rate/session tracking, plus negotiated **Link Speed** (Ethernet: IOKit `IOLinkSpeed`; Wi-Fi: CoreWLAN `transmitRate`) in decimal Gbps/Mbps
- **Disk & SMART**: physical `IOBlockStorageDriver` live read/write + session totals, root `statvfs` capacity & free space, internal NVMe SMART health/wear/TBW/temperature
- **Power**: AppleSMC System (`PSTR`), Adapter (`PDTR`/`PD0R`), and **Fan** RPM, plus Apple-standard **Thermal State** (`NSProcessInfo.thermalState`: Nominal/Fair/Serious/Critical) and **Low Power Mode** (`NSProcessInfo.isLowPowerModeEnabled`)
- **TUI shows verified metrics only**: raw temperatures and the AppleCLPC SoC breakdown are not displayed (source identity not proven); they remain in `--snapshot`/`--json` raw data. Thermal State, Low Power Mode, Memory Pressure, Swap Used, Processes, Link Speed, and Fan RPM are Apple-defined or directly measured, shown with Apple labels and decimal units
- **Zero-allocation ANSI TUI**: Tokyo Night palette, neutral rounded borders, sub-cell eighth-block bars (`▏..█`), right-aligned sparklines with baseline, responsive 2-column / 1-column / compact card (`--compact` / `-c`, or auto-compact below 19 rows, below 56 columns, or one-column below 21 rows; `c` overrides explicitly) / tall layouts, synchronized frame output (`\x1b[?2026h`) for zero flicker, live shortcuts (`c` compact/full, `Space`/`p` pause/resume, `+`/`-` adjust interval 1–10s, `q`/`Q`/`Ctrl-C` clean exit with terminal restore), `NO_COLOR` & `TERM=dumb`/SSH ASCII fallback
- **CLI**: `--snapshot` (plain text) and `--json` (escaped JSON, `null` for unavailable metrics)

## Install (macOS Apple Silicon / Linux)

Requires only a C11 compiler (`clang` via Xcode Command Line Tools on macOS, or `gcc`/`clang` on Linux) and `make`.

```sh
./install.sh
```

`install.sh` runs the full C11 unit test suite (`counter_test` + `monitor_test`) under `-Wall -Wextra -Werror` and **ASan + UBSan**, builds `m4-monitor` with `-O2 -flto` (linking `IOKit`, `CoreFoundation`, and `SystemConfiguration` on macOS with `-Wl,-dead_strip`), smoke-tests `--version`, and atomically installs to `~/.local/bin/m4-monitor`.

Uninstall:

```sh
./uninstall.sh
```

## Usage

```sh
m4-monitor                  # Full TUI (2s refresh, q to quit, c to toggle compact)
m4-monitor --compact        # Compact 1-card mode (great for split panes, ~11 rows)
m4-monitor --interval 1     # 1s refresh
m4-monitor --theme light    # Force high-contrast light palette (auto via COLORFGBG)
m4-monitor --unicode        # Force Unicode glyphs (e.g. over SSH)
m4-monitor --ascii          # Force ASCII glyphs
m4-monitor --diag           # Show sampler timing & wake diagnostics footer
m4-monitor --snapshot       # One-shot text snapshot
m4-monitor --json           # One-shot JSON snapshot
m4-monitor --help           # All options and composable diagnostic isolation flags
```

`--tui-no-net`, `--tui-no-disk`, `--tui-no-thermal`, and `--tui-no-gpu` are composable (combining `--tui-no-net --tui-no-disk` disables both).

## Accuracy Notes

- **Refresh cadence**: CPU/GPU/memory/disk/network follow `--interval` (default 2 s); **power refreshes every 6 s**, SMART every 60 s. Sparkline labels reflect the actual visible history window.
- **Verified-only TUI**: six panels (CPU/GPU/Memory | Network/Disk/Power); detailed layout from 24 rows wide / 36 rows one-column.
- **Unavailable metrics**: displayed as `--` with a hollow `┄` bar track, never a fake `0`.
- **Session totals**: count only while running and awake; bytes transferred during pause (>15 s) or sleep are excluded, and rates show `--` once after resume/wake while a new baseline forms.
- **Storage `used`**: `total - available` from `statvfs` (df-style), which **includes APFS purgeable space** and can differ from Finder.
- **Network**: Ethernet/Wi-Fi rows prefer the default-route primary interface, then the lowest BSD name; totals refuse partial sums when an interface cannot be identified. Link Speed is the negotiated rate, not measured throughput (Ethernet refreshed every 10 s, Wi-Fi every 5 s, or on interface change).
- **Processes/Swap cadence**: process enumeration and swap refresh at most every 2 s.

## Project Layout

```text
src/
  main.c                 CLI entry point
  cli.{c,h}              Argument parser & help/version
  snapshot.{c,h}         Snapshot model, formatters, text/JSON output
  tui.{c,h}              Zero-allocation ANSI TUI (full & compact modes)
  strbuf.h               Fixed-capacity string builder
  probe/                 Platform samplers (macOS Apple Silicon & Linux)
    counter.{c,h}        Pure rate & session counter engine
    sampler_common.c     Monotonic clocks, sleep/wake dispatch, text copy
    sampler_cpu_mem.c    CPU (E/P topology), loadavg, uptime, memory
    sampler_net.c        Network counters, IPv4, Ethernet & Wi-Fi
    sampler_disk.c       Disk I/O, root capacity, internal NVMe SMART
    sampler_gpu.c        GPU utilization & memory (IOAccelerator)
    sampler_thermal.c    AppleSMC, IOHID, fan RPM, AppleCLPC SoC power
    term.{c,h}           POSIX raw terminal & key polling
test/
  counter_test.c         Unit tests for counter engine
  monitor_test.c         Unit tests for formatters, CLI, JSON, and TUI layout
```

## Development

```sh
make test       # Build & run all unit tests under ASan + UBSan
make            # Build optimized LTO binary at build/m4-monitor
make install    # Install to ~/.local/bin (override with PREFIX=...)
make clean
```
