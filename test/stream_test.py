"""Exercise the real CLI, including backpressure and session continuity."""
import json
import os
import select
import subprocess
import sys
import time

binary = sys.argv[1] if len(sys.argv) > 1 else "build/m4-monitor"

def record(child):
    assert select.select([child.stdout], [], [], 10)[0], "sampler timeout"
    line = child.stdout.readline()
    assert line.endswith(b"\n"), line[:100]
    return json.loads(line)

for args in (["--on-demand"], ["--json-stream", "--json"],
             ["--json-stream", "--serial"], ["--json-stream", "--interval=0"],
             ["--json-stream", "--on-demand", "--interval=1"]):
    assert subprocess.run([binary, *args], capture_output=True, timeout=5).returncode == 2

with subprocess.Popen([binary, "--json-stream", "--on-demand"],
                      stdin=subprocess.PIPE, stdout=subprocess.PIPE, bufsize=0) as child:
    try:
        samples = []
        for i in range(3):
            assert not select.select([child.stdout], [], [], 0.55)[0]
            child.stdin.write(b"\n")
            samples.append(record(child))
            if i == 0 and os.getenv("M4_TEST_GIT_TRAFFIC"):
                subprocess.run(["git", "ls-remote", "origin", "HEAD"], check=True, timeout=10)
        child.stdin.close()
        assert child.wait(timeout=5) == 0
        for key in ("network_session_down_bytes", "network_session_up_bytes",
                    "disk_session_read_bytes", "disk_session_write_bytes"):
            values = [s[key] for s in samples if s[key] is not None]
            print(key, values)
            assert values == sorted(values)
            if os.getenv("M4_TEST_GIT_TRAFFIC") and key.startswith("network"):
                assert values[-1] >= values[1] > values[0]
        if sys.platform.startswith("linux"):
            with open("/proc/meminfo") as f:
                totals = {k: int(v.split()[0]) for k, v in
                          (line.split(":") for line in f if line.startswith("Swap"))}
            assert samples[-1]["swap_total_bytes"] == totals["SwapTotal"] * 1024
            assert 0 <= samples[-1]["swap_used_bytes"] <= samples[-1]["swap_total_bytes"]
        if sys.platform == "darwin":
            assert samples[0]["inventory"] and samples[0]["inventory"] == samples[-1]["inventory"]
    finally:
        if child.poll() is None:
            child.kill()

with subprocess.Popen([binary, "--json-stream", "--interval=1", "--tui-min"],
                      stdout=subprocess.PIPE) as child:
    try:
        assert record(child)["network_down_bps"] is None
        start = time.monotonic()
        record(child)
        assert time.monotonic() - start >= 0.85
    finally:
        child.terminate()
