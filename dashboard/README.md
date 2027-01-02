# Nadi Living Dashboard

Use Ember for Keep Awake. Nadi only monitors system activity.

One ZeroKit window shows the live bloom, selected history, a contextual detail strip and four summaries. Click the bloom to cycle metrics. Hover over the graph for timestamps and values. Select a metric to see CPU cores, GPU channels, memory categories, network links or cooling details. Click anywhere in a summary, the GPU strip or Inventory to inspect details in place. Nadi follows the first supported macOS language (English or Indonesian), falling back to English. Scroll inside a long panel and press Escape to dismiss it.

Rata-rata (average) and Puncak (peak) use the valid readings among the latest 60 samples. The time axis uses actual sample times. Missing values and intervals over four seconds break the line. Network statistics show downloads and uploads separately. RAM uses GiB. CPU and GPU plots adapt to the window peak and show their scale. Hover a memory segment for its category and size. The network graph uses a shared scale with decimal B/s, kB/s or MB/s labels, with separate download and upload session totals in the summary. The bloom stops animating when paused, hidden, covered by a detail panel or when Reduce Motion is enabled.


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

The charts show the last 60 available readings, equally spaced by sample, with the elapsed time from first to last. Inventory refreshes at most every 30 seconds. For sensor intervals and pause gaps see the [guide](../docs/guide.md).

## Shortcuts

- 1–5 select CPU, GPU, memory, network or fan
- I opens system inventory
- T switches between light and dark
- ? shows shortcuts
- `Space` / `p`: pause or resume polling
- `r`: request a sample while running
- `⌥⌘I`: toggle ZeroKit Metal DevTools (`InspectorOverlay`)

## Headless Check

```sh
swift run M4Dashboard --agent-inspect --assert-invariants
```
