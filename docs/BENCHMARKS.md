# Benchmarks — hand-written containers vs the standard library

`benchmarks/bench_containers.cpp` races the four hand-written data
structures against their `std` equivalents, using the same access
patterns the application itself produces (string-keyed user lookups,
an always-sorted car index, a booking min-heap, an insertion-ordered
fleet list).

Run it yourself — numbers are machine-dependent:

```bash
make bench        # builds with -O2 and runs ./bench_containers
```

## Results

One representative run, `g++ 14.2 -O2`, fixed seed `12345`, 2-core
Intel Xeon VM. Expect ±20 % run-to-run noise; the *ratios* are the
stable part. Lower is better.

| Scenario                              | ours     | std      | ratio |
|---------------------------------------|---------:|---------:|------:|
| AVLTree vs `std::map`: insert 400k shuffled | 224.5 ms | 227.2 ms | **0.99x** |
| AVLTree vs `std::map`: 200k mixed lookups   | 342.8 ms | 318.2 ms | 1.08x |
| AVLTree vs `std::map`: full in-order walk   | 276.2 ms | 257.1 ms | 1.07x |
| HashTable vs `std::unordered_map`: 400k string inserts | 97.0 ms | 115.0 ms | **0.84x** |
| HashTable vs `std::unordered_map`: 200k lookups        | 136.0 ms | 93.1 ms  | 1.46x |
| HashTable vs `std::unordered_map`: 200k erases         | 112.3 ms | 99.2 ms  | 1.13x |
| PriorityQueue vs `std::priority_queue`: 500k push + drain | 72.3 ms | 53.4 ms | 1.36x |
| DoublyLinkedList vs `std::list`: 400k pushBack  | 9.8 ms  | 10.3 ms | **0.95x** |
| DoublyLinkedList vs `std::list`: forward walk   | 11.1 ms | 10.8 ms | 1.02x |
| DoublyLinkedList vs `std::list`: 200k popFront  | 8.6 ms  | 10.6 ms | **0.81x** |

### The AVL height bound, measured

After 400,000 shuffled inserts the tree height is **22** — within the
theoretical AVL bound of `1.44 · log2(n)` ≈ 25.6 for that size. This
is the same worst-case property the unit suite asserts for ascending
(adversarial) input; here it is confirmed at scale under shuffled
input.

## Reading the numbers honestly

- **Where the hand-written code wins** (insert-heavy workloads, list
  pops): node layout is fixed at compile time — no red-black
  recoloring, no library policy plumbing, and `DoublyLinkedList`
  nodes hold neither allocator state nor a sentinel.
- **Where `std` wins** (lookup-dominated phases): libstdc++ ships
  cache-tuned internals and a faster string hash path. A 1.3–1.5x gap
  on lookups is the normal price of a from-scratch table — the point
  of the project is the *engineering*, not beating the standard
  library.
- Nothing here is cherry-picked: every scenario we run is printed,
  wins and losses alike. The suite exists to prove the containers are
  *in the same league* as the standard ones while staying readable,
  dependency-free and teaching-friendly — which they are.

---

## Scale & load — the whole system (measured v3.15.0)

The container races above measure data structures in isolation. This
section measures the *program*: load a large dataset from disk, serve
the REST API, hold it in memory. Everything is reproducible with
`scripts/bench_gen.py`, `scripts/bench_boot.py` and
`scripts/bench_rest.py` (see [DEVELOPMENT.md](DEVELOPMENT.md)). The
v3.14.0 edition of this page cited those scripts without shipping them;
they are in the repository since v3.15.0.

**Workload.** 1,001 accounts, 500 cars, 10,000 non-overlapping
bookings starting tomorrow and 5,000 audit entries, generated into
`data/` in the exact formats the program writes.

**Environment.** WSL2 (Ubuntu 26.04) on a 12-thread Windows laptop,
g++ 15.2, CMake Release (`-O3`), localhost loopback. Numbers from a
different machine are not comparable — compare ratios.

| Measurement | Result |
|---|---|
| Boot-to-listening (load everything, then answer `/health`) | **15.9 ms median** over 5 spawns (15.3–17.2 ms) |
| Peak RSS holding that state | **7.8 MiB** |
| Unit suite, 6,253 checks | 2.3 s release · 38 s under ASan + UBSan |
| `GET /cars` — 500 cars, 64 KB | p50 0.95 ms · p95 1.19 ms |
| `GET /stats` | p50 0.35 ms · p95 0.55 ms |
| `GET /monthly` | p50 0.20 ms · p95 0.36 ms |
| `GET /audit?limit=500` — 51 KB | p50 0.93 ms · p95 1.87 ms |
| `GET /pickups?days=30` — 233 KB | p50 2.45 ms · p95 3.46 ms |
| `GET /cars/{name}` | p50 0.22 ms · p95 0.34 ms |

Methodology: REST numbers come from one sequential localhost client
(Python `urllib`, 150 individually timed requests per endpoint) — they
report client-observed latency, not a load-test ceiling; the server
handles one connection at a time by design. Boot time is spawn → first
successful `/health`, five fresh processes, stopped with SIGTERM.

### What v3.15.0 changed, measured on the same machine

| | v3.14.0 | v3.15.0 |
|---|---|---|
| `loadData()` on the dataset above, in-process, best of 20 | 9.4 ms | 11.1 ms — every row is now strictly parsed and checked for integrity (overlaps, duplicates, references); the first hardened draft took 12.0 ms until a quadratic duplicate check and per-character reads were removed |
| PBKDF2-HMAC-SHA256, 100,000 iterations | 236 ms | 60 ms (allocation-free HMAC with precomputed key pads, identical output) |
| One login at the production setting | 236 ms (100k iterations) | ~355 ms (600k iterations — six times the attacker's cost) |
| Unit suite under ASan + UBSan | 420 s | 38 s (most of it was the slow PBKDF2) |
| `GET /pickups` | always an empty list (bug) — the old 0.17 ms row measured nothing | the real fleet-wide schedule |

Honest framing: a single-user course project does not compete with a
server database product, and these numbers do not claim to. What they
show is that the hand-built structures carry a real small-fleet
workload (10,000 bookings loaded and validated in about 11 ms, the
whole state in under 8 MiB) with zero dependencies. We have not
benchmarked competing products and make no comparative claims.
