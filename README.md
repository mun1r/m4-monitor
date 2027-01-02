# m4-monitor

Terminal system monitor for Apple Silicon and Linux. Track CPU, GPU, fan speed, memory, disk, network, thermal state and power source where supported.

With a C11 compiler and Make, run from the repository root:

```sh
./install.sh
~/.local/bin/m4-monitor
```

On macOS, the installer also installs Ember in `~/Applications`. Install [Nadi](https://github.com/mun1r/nadi) separately to use the ⌘N shortcut in Ember.

Press `c` for compact mode, `Space` to pause and `q` to quit. Use `--json` for a single snapshot or `--json-stream --interval 2` for continuous JSON.

This repository contains two tools.

- `m4-monitor` — zero-dependency C11 CLI/TUI monitor (macOS and Linux).
- `Ember.app` — macOS Keep Awake menu bar utility with timers, sleep modes, and shortcuts to Nadi and m4-monitor (installed into `~/Applications` by `./install.sh`).

[Usage and sensor notes](docs/guide.md) · [MIT license](LICENSE) · [Notices](NOTICE)


### Ember controls

Ember starts inactive. The switch uses the duration shown under the mode selector. Selecting a preset starts it immediately. Switching between system and display modes preserves the deadline.

Use Custom for up to seven days. Enter `1:30`, `90`, `1h 30m` or `1 jam 30 menit`. Return starts the session and Escape cancels editing. The popover follows the first supported macOS language (English or Indonesian).

Settings includes the menu bar countdown, optional duration memory across launches (including unlimited), launch at login on macOS 13+ and About Ember. Login registration may require approval in System Settings. With the popover open, ⌘N opens Nadi and ⌘T opens the bundled m4-monitor in Terminal.
