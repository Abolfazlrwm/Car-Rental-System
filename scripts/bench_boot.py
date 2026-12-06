#!/usr/bin/env python3
"""Boot-to-listening and memory for a large data/ folder.

    python3 scripts/bench_boot.py BINARY DATADIR [--runs 5] [--port 8301]

Spawns `BINARY --serve PORT` with DATADIR's parent as working directory
(the program reads ./data), measures the time until GET /health answers,
reads the peak resident set size from /proc/<pid>/status (Linux only),
then stops the server with SIGTERM. Prints median, min and max.
"""
import argparse
import os
import signal
import statistics
import subprocess
import time
import urllib.request


def peak_rss_mib(pid):
    try:
        with open(f"/proc/{pid}/status") as status:
            for line in status:
                if line.startswith("VmHWM:"):
                    return int(line.split()[1]) / 1024.0
    except OSError:
        pass
    return float("nan")


def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("binary")
    parser.add_argument("datadir", help="the data/ folder to load")
    parser.add_argument("--runs", type=int, default=5)
    parser.add_argument("--port", type=int, default=8301)
    args = parser.parse_args()
    workdir = os.path.dirname(os.path.abspath(args.datadir.rstrip("/")))
    times, rss = [], []
    for _ in range(args.runs):
        t0 = time.perf_counter()
        proc = subprocess.Popen([os.path.abspath(args.binary), "--serve", str(args.port)], cwd=workdir,
                                stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        while True:
            try:
                urllib.request.urlopen(f"http://127.0.0.1:{args.port}/health", timeout=1).read()
                break
            except OSError:
                if proc.poll() is not None:
                    raise SystemExit("server exited before answering /health")
                time.sleep(0.001)
        times.append((time.perf_counter() - t0) * 1000.0)
        rss.append(peak_rss_mib(proc.pid))
        proc.send_signal(signal.SIGTERM)
        proc.wait(timeout=10)
    print(f"boot-to-listening: median {statistics.median(times):.1f} ms "
          f"(min {min(times):.1f}, max {max(times):.1f}) over {args.runs} runs")
    print(f"peak RSS: {max(rss):.1f} MiB")


if __name__ == "__main__":
    main()
