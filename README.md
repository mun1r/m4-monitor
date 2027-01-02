# m4-monitor

Terminal system monitor for Apple Silicon and Linux. Track CPU, GPU, fan speed, memory, disk, network, thermal state and power source where supported.

With a C11 compiler and Make, run from the repository root:

```sh
./install.sh
~/.local/bin/m4-monitor
```

On macOS 14+ with Swift 6, the installer adds Nadi and Ember to `~/Applications`. Use `make install-nadi` for Nadi alone or `INSTALL_NADI=0 ./install.sh` for CLI and Ember only.

Press `c` for compact mode, `Space` to pause and `q` to quit. Use `--json` for a single snapshot or `--json-stream --interval 2` for continuous JSON.

This repository includes three standalone apps backed by the same native sensor probes:

- `m4-monitor` — zero-dependency C11 CLI/TUI monitor (macOS and Linux).
- `Ember.app` — macOS Keep Awake menu bar utility with timers, sleep modes, and shortcuts to Nadi and m4-monitor (installed into `~/Applications` by `./install.sh`).
- **Nadi** — macOS full-window Metal dashboard built with ZeroKit in [`dashboard/`](dashboard/README.md) (open `~/Applications/Nadi.app` in Finder), reading live JSON from one persistent `m4-monitor --json-stream --on-demand` process.

[Usage and sensor notes](docs/guide.md) · [Dashboard](dashboard/README.md) · [MIT license](LICENSE) · [Notices](NOTICE)
