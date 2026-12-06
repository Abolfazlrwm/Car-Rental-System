#!/usr/bin/env python3
"""Client-observed REST latency, one sequential client.

    python3 scripts/bench_rest.py [--port 8301] [--requests 150]

Expects a running `car_rental --serve PORT`. Times every request of a
single sequential client and prints p50, p95 and the resulting request
rate per endpoint - client-observed latency, not a load-test ceiling.
"""
import argparse
import statistics
import time
import urllib.request

ENDPOINTS = ["/cars", "/stats", "/monthly?year=2026&month=12", "/audit?limit=500",
             "/pickups?days=30", "/cars/Car%200001"]


def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--port", type=int, default=8301)
    parser.add_argument("--requests", type=int, default=150)
    args = parser.parse_args()
    for path in ENDPOINTS:
        samples = []
        size = 0
        for _ in range(args.requests):
            t0 = time.perf_counter()
            with urllib.request.urlopen(f"http://127.0.0.1:{args.port}{path}", timeout=5) as r:
                size = len(r.read())
            samples.append((time.perf_counter() - t0) * 1000.0)
        samples.sort()
        p50 = statistics.median(samples)
        p95 = samples[int(len(samples) * 0.95) - 1]
        print(f"GET {path:30} p50 {p50:6.2f} ms  p95 {p95:6.2f} ms  "
              f"~{1000.0 / statistics.mean(samples):6.0f} req/s  ({size} bytes)")


if __name__ == "__main__":
    main()
