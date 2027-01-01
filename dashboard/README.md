# Nadi (ZeroKit)

Standalone macOS full-window system monitor dashboard built with [ZeroKit](https://github.com/OskarGroth/ZeroKit) (Swift 6 + Metal, macOS 14+).

It reads and decodes `m4-monitor --json-stream --on-demand` on a background queue (keeping `m4-monitor` CLI/TUI and `Ember.app` zero-dependency) and preserves the same measurement boundaries (no unverified SMC watts, die temperatures, or GPU memory bytes).

## Build and Run (macOS 14+)

Open `Nadi.app` from Finder or Spotlight. The app includes its own sampler and icon. To install the standalone app from source, run `make install-nadi` from the repository root with Swift 6. The default destination is `~/Applications`. Set `NADI_APP_DIR` to override it. Use `make uninstall-nadi` to remove it.

For development without the app bundle, first install `m4-monitor` from the repository root (`./install.sh`), then:

```sh
cd dashboard
swift build
swift run M4Dashboard
```

Set `M4_MONITOR_BIN=/path/to/m4-monitor` if the binary is not in `~/.local/bin/m4-monitor`, `../build/m4-monitor`, `/opt/homebrew/bin/m4-monitor`, or `/usr/local/bin/m4-monitor`.

## Sampling

The packaged app uses its embedded CLI. For development, reinstall the CLI together with the dashboard. An older binary that only knows `--json` cannot serve the stream. The dashboard requests one sample every two seconds. Pause stops requests and keeps the same process alive. Refreshes during an outstanding request are skipped. There is an eight-second deadline, after which the next tick can start a new sampler. Session totals retain the last successful counts across restarts. Traffic while disconnected cannot be reconstructed.

Select CPU, GPU, Memory or Network to see utilization, used memory or download speed. All four histories keep updating while polling. Average and Peak use the same last 60 valid readings as the selected chart, including zeros. Samples are equally spaced with elapsed time from first to last. Expand System Details for upload speed, session totals, GPU activity, swap, hardware and inventory. Inventory refreshes at most every 30 seconds. For sensor intervals and pause gaps see the [guide](../docs/guide.md).

## Shortcuts

- `1` through `4` select CPU, GPU, Memory and Network respectively
- `d` toggles System Details and Escape collapses it
- `Space` / `p`: pause or resume polling
- `a`: toggle Keep Awake (`PreventUserIdleSystemSleep`)
- `r`: request a sample while running
- `⌥⌘I`: toggle ZeroKit Metal DevTools (`InspectorOverlay`)

## Headless Check

```sh
swift run M4Dashboard --agent-inspect --assert-invariants
```
