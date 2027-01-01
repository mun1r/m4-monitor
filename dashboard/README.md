# M4Dashboard (ZeroKit)

Standalone macOS full-window system monitor dashboard built with [ZeroKit](https://github.com/OskarGroth/ZeroKit) (Swift 6 + Metal, macOS 14+).

It reads live metrics from `m4-monitor --json` off the main thread (keeping `m4-monitor` CLI/TUI and `Ember.app` zero-dependency) and preserves the same measurement boundaries (no unverified SMC watts, die temperatures, or GPU memory bytes).

## Build and Run (macOS 14+)

First install `m4-monitor` from the repository root (`./install.sh`), then:

```sh
cd dashboard
swift build
swift run M4Dashboard
```

Set `M4_MONITOR_BIN=/path/to/m4-monitor` if the binary is not in `~/.local/bin/m4-monitor`, `../build/m4-monitor`, `/opt/homebrew/bin/m4-monitor`, or `/usr/local/bin/m4-monitor`.

## Shortcuts

- `1` / `2`: switch **Overview** / **Inventory**
- `Space` / `p`: pause or resume polling
- `a`: toggle Keep Awake (`PreventUserIdleSystemSleep`)
- `r`: refresh immediately
- `⌥⌘I`: toggle ZeroKit Metal DevTools (`InspectorOverlay`)

## Headless Check

```sh
swift run M4Dashboard --agent-inspect --assert-invariants
```
