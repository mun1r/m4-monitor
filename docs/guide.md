# Using m4-monitor

## Build and install

On macOS, install Xcode Command Line Tools. On Linux, use Make and a C11 compiler with sanitizer and LTO support, such as GCC.

Run `./install.sh` from the repository root. It runs the tests with AddressSanitizer and UndefinedBehaviorSanitizer, builds the optimized binary, checks its version and installs it in `~/.local/bin`. Add that directory to your PATH or use the full path. On macOS, `./install.sh` also builds and installs `Ember.app` and `Nadi.app` (macOS 14+, Swift 6, network access to fetch ZeroKit) in `~/Applications` (set `EMBER_APP_DIR` to override both or `NADI_APP_DIR` for Nadi alone, or use `INSTALL_NADI=0` to skip Nadi). Run `./uninstall.sh` to remove the binary (and both apps on macOS). Set `M4_MONITOR_PREFIX` to the same custom binary directory for both scripts.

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

- **Full view.** At 100 columns by 30 rows or larger, the left column shows CPU, per-core bars, GPU and memory. The right shows system, fan, disk, SMART and network. CPU and download history use Braille lines in Unicode mode. GPU history appears when space allows. Lines connect valid samples and break at missing readings. CPU and GPU scales adapt to the peak. Life shows remaining SSD endurance. Averages and peaks use the last 60 samples and ignore missing values. Smaller terminals combine panels or switch to compact mode.
- **Details.** The bracketed number next to each sensor opens its detail view. Use 1–8 for CPU, GPU, memory, network, disk, system, fan and SMART respectively. Press j/k to scroll or Esc to return. A row counter shows the visible range in long views. Waiting for data marks the first missing reading. No readings means the entire sample window lacks valid data. The overview shows up to 20 cores. Open 1 for all cores.
- **Shortcuts.** Press ? for help or comma for preferences. T cycles themes, D toggles diagnostics, U toggles ASCII and N toggles optional Nerd Font icons in Unicode mode. Set `M4_NERD_FONT=1` to enable icons at startup.
- **Export.** Press S to preview, P to freeze or resume, then F for text or G for JSON. Each export creates a private `m4-snapshot-XXXXXX` file in the working directory. On macOS the inventory is fetched when entering inventory views. The serial number is excluded. Use `--json-stream` for continuous output.
- **Visual hierarchy and alerts.** The dashboard uses a neutral canvas with one calm primary accent (slate blue). Amber and red appear only for active conditions: `memory_pressure` Warning/Critical, `thermal_state` Fair/Serious/Critical, `SMART WARNING`, and storage `>= 75%` / `>= 90%`. Every color cue is paired with explicit text, and abnormal conditions also surface as header badges (`[SMART WARNING]`, `[MEM WARNING/CRITICAL]`, `[THERMAL FAIR/SERIOUS/CRITICAL]`). Narrow headers shorten badges and show critical alerts first. In both views, `Rated` identifies adapter capacity.
- **Network units.** Ethernet link speed and Wi-Fi transmit rate are in bits per second (`link_speed_bps` in JSON). Traffic rates use bytes per second. The link rate does not measure actual throughput.
- **Sources (public OS APIs).** NSProcessInfo supplies thermal state and Low Power Mode. IOPowerSources reports power source and adapter rating. `kern.memorystatus_vm_pressure_level` supplies kernel memory pressure levels (`1`/`2`/`4`). Mach `host_processor_info` and `host_statistics64` supply CPU and memory metrics. P/E cluster topology reads `IODeviceTree:/cpus` and falls back to unknown on missing or conflicting claims.
- **Optional undocumented drivers (read-only).** On macOS, `IOAccelerator` `PerformanceStatistics` supplies device, renderer, and tiler percentages independently (preferring an accelerator with all three counters during initial scan). `AppleSMC` supplies the fastest readable fan (`F<i>Ac`) and its own maximum (`F<i>Mx`) every six seconds or later (zero RPM is valid; readings `>= 20000` RPM are rejected; equal RPM prefers a fan with a readable max). Internal NVMe SMART uses `IONVMeSMARTInterface` COM UUIDs to read the standard 512-byte log; `smart_status_ok` is a **composite policy** (no critical warning, zero media errors, `spare >= threshold`, and `percentage_used < 100`), not a single raw NVMe flag. These driver keys are undocumented and may vary by device.
- **Excluded readings.** The driver’s “In use system memory” has no verified equivalence to total GPU memory. [Metal resource allocation](https://developer.apple.com/documentation/metal/mtldevice/currentallocatedsize) is a different measure. [Stats sensor definitions](https://github.com/exelban/stats/blob/master/Modules/Sensors/values.swift) identify PSTR as system total, PDTR as DC input and PD0R as DC rail power. Their measurement boundaries on the M4 remain unverified. The monitor omits those watts, SMC die temperatures, and AppleCLPC estimates.
- **Timing.** Refresh defaults to 2 seconds (1–10 seconds). Power source and fan use a 6-second minimum interval; SMART uses 60 seconds. Chart labels show elapsed time between the first and last visible samples, rounded to seconds. A single sample has no span.
- **Output change.** JSON clients should drop top-level `gpu_memory_in_use_bytes`, `temperature_c`, `power_mw` and `soc_power_mw`. Supported fields with unavailable readings generally show `--` or JSON `null`.
- **Memory and disk.** On macOS, used memory follows Activity Monitor convention (app + wired + compressed). Used storage equals total minus available space (`statvfs`) and includes APFS purgeable space, so it can differ from Finder.
- **Units.** RAM, storage, network, and disk I/O use binary units (`KiB`/`MiB`/`GiB`, base 1024); NVMe SMART lifetime read/written uses SI decimal `TB` (`512,000 B` data units / `1e12`), matching vendor TBW ratings and `smartctl`.
- **Network and disk rates.** Rates need two readings. Long sampling gaps and sleep can reset the baseline. Network totals can be unavailable when an interface cannot be identified.
- **Diagnostics.** Use `--diag` to inspect sampler timings. Combine isolation flags to narrow down a slow sampler. Use `--tui-no-smart` to skip SMART alone, `--tui-no-gpu` to skip GPU alone, and `--tui-no-thermal` to skip fan and power-state sampling. See `--help` for all flags.

## Additional macOS readings

The C11 core uses a small Objective-C bridge on macOS. No third-party libraries are required. Full mode uses spare rows for details. Compact mode preserves its eight rows. Both show hardware and OS details when the header has room.

| Reading | Source and meaning |
| --- | --- |
| Model, chip, macOS | `hw.model`, `machdep.cpu.brand_string` and `kern.osproductversion`. The model is an identifier. |
| Pageouts, comp, decomp | [Mach VM statistics](https://github.com/apple-oss-distributions/xnu/blob/main/osfmk/mach/vm_statistics.h). Cumulative page counts since boot, distinct from compressed memory in bytes. |
| Wi-Fi | [CoreWLAN](https://developer.apple.com/documentation/corewlan/cwinterface) reports RSSI and noise in dBm, channel number and active PHY mode for the selected interface. Sampled at most every five seconds unless the interface changes. |
| Power source and rated watts | [IOPowerSources](https://developer.apple.com/documentation/iokit/iopowersources_h). Rated capacity differs from measured power draw. A desktop Mac may report no external adapter rating. |

### Continuous JSON

`m4-monitor --json-stream --interval 2` writes one flushed JSON object per line, with the same fields as `--json`. The first record follows a one-second warm-up. Later samples wait 1–10 seconds (default 2) between records. The CLI keeps sensor caches and network and disk counters in one process. macOS inventory is reused for 30 seconds. Gaps over 15 seconds rebase throughput without clearing previously counted bytes. Shorter gaps include traffic since the previous reading.

For a dashboard or script, use `--json-stream --on-demand` without an interval. Write a newline to stdin for each record, flush the request, read one line, and close stdin to stop. Both streaming modes reject `--serial`, `--json` and `--snapshot`. Sensor filters such as `--tui-min` still apply.

### One-shot reports

Run `m4-monitor --json` or `m4-monitor --snapshot`. The `inventory` object is collected once per report. Missing entries indicate unavailable or disabled sources.

- CoreGraphics reports active display mode pixel dimensions and nominal refresh rate. A zero refresh rate becomes `null`. It does not describe instantaneous variable refresh.
- Foundation lists visible local volumes under `/Volumes/` with total and available bytes. APFS volumes may share storage. Do not sum their capacities or treat a difference between capacity estimates as purgeable space.
- SystemConfiguration provides the global DNS server list and IPv4 router. Scoped DNS resolvers and destination-specific routes may differ.
- [XNU](https://github.com/apple-oss-distributions/xnu/blob/main/bsd/kern/kern_descrip.c) exposes system-wide open file objects through `kern.num_files`. Multiple descriptors can share one object.

Only `--snapshot --serial` or `--json --serial` requests the platform serial number. Review reports before sharing. IP addresses, DNS, gateways and volume names can identify your network or device even when the serial is omitted.

## Keep Awake menu bar app (macOS)

On macOS, `./install.sh` (or `make menubar && make install-menubar`) builds and installs **Ember** (`Ember.app`, no Dock icon) into `~/Applications`. Override the directory with `EMBER_APP_DIR`.

Launch it from the shell (or Finder/Spotlight once indexed):

```sh
open "$HOME/Applications/Ember.app"
```

- **Launch from Ember.** Open Nadi (⌘N) opens the standalone dashboard. Open m4-monitor in Terminal (⌘T) starts the bundled TUI without shell setup. Press q to exit the TUI.
- **Indicator (Apple HIG).** Template SF Symbol with `appearsDisabled`: dimmed outline (`cup.and.saucer`) when Off, solid filled cup (`cup.and.saucer.fill`) when keeping the system awake, solid sun (`sun.max.fill`) when also keeping the display awake.
- **Ember popover.** Left- or right-click the menu bar icon. The switch starts the last duration used in this run (initially one hour) or stops Keep Awake. Select a preset, Always, or Custom, then choose System Only or System & Display. The ring shows time remaining. Use Settings → Show Countdown to display the remaining time in the menu bar. Use ⌘Q to quit.
- **Assertions and timers.** `System Only` uses IOKit `PreventUserIdleSystemSleep`; `System & Display` uses `PreventUserIdleDisplaySleep` (verify while active with `pmset -g assertions`). `Custom…` accepts `45m`, `1h 30m`, `2.5h`, `1d 2h`, `1:30`, `90s`, or bare minutes like `90` (up to 7 days).
- **Idle behavior.** Ember runs a repeating timer only for timed sessions. It does not sample hardware or network activity. The bundled binary supports `--help` and `--version` without opening AppKit.
