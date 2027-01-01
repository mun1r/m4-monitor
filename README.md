# m4-monitor

Terminal system monitor for Apple Silicon and Linux. Track CPU, GPU, fan speed, memory, disk, network, thermal state and power source where supported.

With a C11 compiler and Make, run from the repository root:

```sh
./install.sh
~/.local/bin/m4-monitor
```

Press `c` for compact mode, `Space` to pause and `q` to quit. Use `--json` for a single snapshot.

On macOS, `./install.sh` also builds and installs `M4 Awake.app` (standalone Keep Awake menu bar utility with timers, sleep modes, and a live system summary) into `~/Applications`.

[Usage and sensor notes](docs/guide.md) · [MIT license](LICENSE) · [Notices](NOTICE)
