# m4-monitor

Lightweight CLI/TUI system monitor for Apple Silicon (Mac mini M4), pure C11, no external dependencies, no `sudo`. The TUI shows **verified metrics only**, with Apple-standard labels and decimal units; unavailable values are `--`, never a fake `0`.

## Features

- **CPU** — total, Performance/Efficiency clusters, per-core, Load Average (1m 5m 15m), Processes
- **GPU** — utilization, Renderer, Tiler, Memory in use (`IOAccelerator`)
- **Memory** — App + Wired + Compressed, Cached Files, Swap Used, Memory Pressure
- **Network** — Ethernet + Wi-Fi rate/session/IPv4, negotiated Link Speed
- **Disk** — Read/Write + Session, Storage used/available, internal NVMe SMART
- **Power** — System, Adapter, Fan RPM, Thermal State (Nominal/Fair/Serious/Critical), Low Power Mode

Raw temperatures and the AppleCLPC SoC breakdown are not displayed (source identity unproven); they remain in `--snapshot`/`--json` raw data. Thread total is not shown: no complete unprivileged source exists, so a partial sum is never presented as a total.

## Install

Requires a C11 compiler and `make` (Xcode Command Line Tools on macOS).

```sh
./install.sh     # test (ASan+UBSan), build -O2 -flto, install ~/.local/bin/m4-monitor
./uninstall.sh
```

## Usage

```sh
m4-monitor                  # TUI, 2s refresh
m4-monitor --compact        # compact card
m4-monitor --interval 1     # 1s refresh (1–10)
m4-monitor --snapshot       # one-shot text
m4-monitor --json           # one-shot JSON, null = unavailable
m4-monitor --help           # all options
```

Keys: `c` compact/full, `Space`/`p` pause, `+`/`-` interval, `q` quit.

## Accuracy

- CPU/GPU/Memory/Disk/Network follow `--interval`; Power every 6 s, SMART every 60 s.
- Session totals count only while running and awake; pause/sleep bytes are excluded.
- Storage used includes APFS purgeable space and can differ from Finder.
- Network totals refuse partial sums; Link Speed is negotiated rate, not throughput.

## Development

```sh
make test    # unit tests under ASan + UBSan
make         # optimized binary at build/m4-monitor
```

## License

MIT — see [LICENSE](LICENSE) and [NOTICE](NOTICE).
