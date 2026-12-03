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

## Scale & load — the whole system (measured v3.14.0-dev)

The container races above measure data structures in isolation. This
section measures the *program*: load a large dataset from disk, serve
the REST API, hold it in memory. Everything is reproducible — the
generator and harnesses live in `scripts/bench_gen.py`,
`scripts/bench_boot.py` and `scripts/bench_rest.py`.

**Workload.** 1,000 customers, 500 cars, 10,000 non-overlapping
reservations generated into `data/` in the exact CSV formats the
program itself writes.

**Environment.** This repository's Linux CI-class sandbox (shared
vCPU, kernel 5.10), g++ `-O2` single binary, localhost loopback.
No tuning flags, no special builds.

| Measurement | Result |
|---|---|
| Boot-to-listening (parse all 10,000 reservations, then answer `/health`) | **9.6 ms median** across 5 fresh spawns (9.2–10.5 ms) |
| Peak RSS holding that fleet | **20.6 MiB** |
| Suite wall-clock (5,674 checks) | **2.46 s** |
| `GET /cars` — 500 cars serialized per call | p50 0.80 ms · p95 1.06 ms · ≈1,150 req/s |
| `GET /stats` | p50 0.23 ms · p95 0.40 ms · ≈3,700 req/s |
| `GET /monthly` (report over the loaded fleet) | p50 0.18 ms · p95 0.26 ms · ≈5,600 req/s |
| `GET /audit?limit=500` | p50 0.13 ms · p95 0.23 ms · ≈6,900 req/s |
| `GET /pickups?days=30` | p50 0.17 ms · p95 0.27 ms · ≈3,050 req/s |

Methodology: REST numbers are a single sequential localhost client
(python urllib, 150 individually-timed requests per endpoint) — they
report client-observed latency, not a load-test ceiling. Boot time is
spawn → first successful `/health` response, measured five times.

Honest framing: a single-user course project does not compete with a
server database product, and these numbers do not claim to. What they
do show is that the hand-built structures scale to a real small-fleet
workload (10k bookings parsed in under 10 ms, the whole fleet under
21 MiB) with zero dependencies — which is exactly the niche this
project occupies. We have not benchmarked competing products and make
no comparative claims.
