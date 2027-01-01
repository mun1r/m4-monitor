# m4-monitor

Terminal system monitor for Apple Silicon and Linux. Track CPU, GPU, fan speed, memory, disk, network, thermal state and power source where supported.

With a C11 compiler and Make, run from the repository root:

```sh
./install.sh
~/.local/bin/m4-monitor
```

Press `c` for compact mode, `Space` to pause and `q` to quit. Use `--json` for a single snapshot or `--json-stream --interval 2` for continuous JSON.

This repository includes three standalone apps backed by the same native sensor probes:

- `m4-monitor` — zero-dependency C11 CLI/TUI monitor (macOS and Linux).
- `Ember.app` — macOS Keep Awake menu bar utility with timers, sleep modes, and a compact system summary (installed into `~/Applications` by `./install.sh`).
- `M4Dashboard` — optional macOS full-window Metal dashboard built with ZeroKit in [`dashboard/`](dashboard/README.md) (`cd dashboard && swift run M4Dashboard`), reading live JSON from one persistent `m4-monitor --json-stream --on-demand` process.

[Usage and sensor notes](docs/guide.md) · [Dashboard](dashboard/README.md) · [MIT license](LICENSE) · [Notices](NOTICE)
