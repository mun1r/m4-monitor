# m4-monitor

Terminal system monitor for Apple Silicon and Linux. Track CPU, GPU, fan speed, memory, disk, network, thermal state and power source where supported.

With a C11 compiler and Make, run from the repository root:

```sh
./install.sh
~/.local/bin/m4-monitor
```

Press `c` for compact mode, `Space` to pause and `q` to quit. Use `--json` for a single snapshot.

This repository builds two standalone apps sharing the same native sensor probes: `m4-monitor` (CLI/TUI) and, on macOS, `Ember.app` (Keep Awake menu bar utility with timers, sleep modes, and a compact system summary, installed into `~/Applications` by `./install.sh`).

[Usage and sensor notes](docs/guide.md) · [MIT license](LICENSE) · [Notices](NOTICE)
