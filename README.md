# Final Exam - Warehouse Inventory Optimization

**Data Structure & Algorithm Final Exam | C++17 | IT N 2025**

**KILAT v2** (Key-Indexed Line-packed Adaptive Table) is a proposed hybrid numeric indexing algorithm for warehouse inventory. It combines a compact, tombstone-free hash table with an adaptive radix-prefix-guided sorted index to support fast exact-match lookup, ordered lookup, and dynamic key replacement.

This repository contains an empirical benchmark of **nine indexing/search algorithms**, using a reproducible synthetic sparse-ID workload of **16,384 keys and 100,000 queries**.

![C++17](https://img.shields.io/badge/C%2B%2B-17-00599C?logo=cplusplus&logoColor=white)
![Platform](https://img.shields.io/badge/Platform-Linux-FCC624?logo=linux&logoColor=black)
![Project](https://img.shields.io/badge/Project-DSA%20Final%20Exam-267A80)

> **Scope:** This is an academic prototype and key-index benchmark, not a production warehouse management application. All experimental keys and queries are synthetic. The index stores numeric keys rather than full inventory records.

## Table of Contents

- [Background and problem statement](#background-and-problem-statement)
- [Midterm reflection and improvement](#midterm-reflection-and-improvement)
- [Project objectives](#project-objectives)
- [Algorithms compared](#algorithms-compared)
- [Proposed algorithm: KILAT v2](#proposed-algorithm-kilat-v2)
- [Algorithm complexity](#algorithm-complexity)
- [Dataset and experimental methodology](#dataset-and-experimental-methodology)
- [Benchmark results](#benchmark-results)
- [Correctness validation](#correctness-validation)
- [Getting started](#getting-started)
- [Source code organization](#source-code-organization)
- [Critical evaluation and trade-offs](#critical-evaluation-and-trade-offs)
- [Future development](#future-development)
- [Conclusion](#conclusion)
- [References](#references)
- [Project information](#project-information)

## Background and Problem Statement

Warehouse systems frequently look up an item by its unique identifier to check inventory status, identify a storage location, or support order picking. As the number of item identifiers grows, inefficient lookup can make repeated operations more expensive.

Different data structures solve different aspects of this problem:

- **Linear Search** is simple, but may inspect every key.
- **Binary Search** reduces search complexity, but maintaining a sorted array can require shifting elements.
- **Hash Table** offers expected constant-time exact lookup under suitable conditions, but does not directly preserve numeric order.
- **Direct Address Table (DAT)** is fast for a bounded key universe, but wastes memory when identifiers are sparse.
- **AVL Tree** supports ordered operations and guarantees logarithmic lookup and updates, but requires node storage and rotation logic.

The central question is:

> How can a warehouse inventory index combine efficient exact-match lookup, ordered lookup, and dynamic updates while avoiding unnecessary memory allocation for a sparse identifier universe?

KILAT v2 addresses this question through a two-layer indexing design rather than a router that only chooses between existing algorithms.

## Midterm Reflection and Improvement

| Aspect | Midterm / earlier final approach | Revised final approach |
|---|---|---|
| Algorithm contribution | Evaluate existing search methods and select a suitable structure | Propose and implement KILAT v2 as an integrated index |
| Dataset | Lecturer-derived parameters or earlier synthetic uniform workload | Independently generated sparse IDs and Zipf-distributed hits |
| Search operations | Mainly exact-match lookup | Exact match and ordered lower-bound lookup |
| Inventory changes | Limited update analysis | Timed delete/insert replacement batches |
| Memory | Theoretical or structure-level estimation | Structure estimation and measured Linux RSS delta |
| Evaluation | Theoretical complexity and individual comparisons | Nine implementations, identical query sequences, median timing, correctness checks, and critical trade-off analysis |
| Critical reflection | Identify faster search structures | Explain why each candidate is selected or rejected for this workload |

The project addresses the transition from theory and algorithm selection to **algorithm design, implementation, empirical benchmarking, and evidence-based selection**.

## Project Objectives

1. Implement common search and indexing algorithms as fair baselines.
2. Explore alternative index designs based on caching, bitmap paging, and adaptive representation.
3. Develop KILAT v2 to balance lookup efficiency, ordered access, update cost, and memory.
4. Compare all applicable candidates using the same synthetic query workload.
5. Measure elapsed time, algorithm-specific work units, estimated structure memory, and actual process RSS deltas.
6. Verify search results, discuss limitations, and identify scenarios where other structures remain preferable.

## Algorithms Compared

| No. | Algorithm | Main design | Role |
|---:|---|---|---|
| 1 | Linear Search | Sequential scan of an unsorted array | Classroom baseline |
| 2 | Binary Search | Search by repeatedly halving a sorted array | Midterm baseline |
| 3 | Hash Table | Open addressing, linear probing, separate state array and tombstones | Exact-lookup baseline |
| 4 | Direct Address Table (DAT) | Key-indexed byte array | Constant-time bounded-universe reference |
| 5 | AVL Tree | Self-balancing binary search tree | Dynamic ordered baseline |
| 6 | CHORD-Cache | 32-entry FIFO hot ring, sparse 256-bit bitmap pages, AVL tree | Alternative hybrid design |
| 7 | Paged Bitmap Index (PBI) | Directory, allocated bitmap pages, summary bitmap | Alternative memory/ordered index |
| 8 | AURA Index | Sparse-to-dense page promotion and frequency-aware LRU hot cache | Alternative adaptive index |
| 9 | **KILAT v2** | Fibonacci hashing, backward-shift deletion, radix-prefix-guided sorted index | **Proposed final solution** |

### Alternative Design Analysis

| Candidate | Motivation | Critical weakness |
|---|---|---|
| CHORD-Cache | Exploit repeated popular queries while supporting ordering | Cache checks, per-page overhead, and duplicate AVL maintenance can outweigh lookup savings |
| PBI | Skip empty pages and avoid a full direct-address array | Directory and summary grow with the ID universe; widely separated keys allocate many pages |
| AURA | Adapt each page to the density of stored offsets and exploit hot keys | Cache scans, frequency tracking and page representation overhead; no ordered API in the benchmark |
| KILAT v2 | Avoid software-cache/page overhead and support both exact and ordered operations | Hash collisions and deferred ordered-index rebuilds can increase worst-case latency |

## Proposed Algorithm: KILAT v2

### Key-Indexed Line-packed Adaptive Table

KILAT v2 is implemented in the `KILATv2Index` class. It uses two representations of the same live key set:

- **Layer 1:** an authoritative single-array hash index for exact membership and mutations.
- **Layer 2:** a derived ordered index for efficient lower-bound queries.

### Architecture

```mermaid
flowchart TD
    A["Warehouse inventory key request"] --> B{"Operation type"}
    B -->|Exact lookup| C["Layer 1: Fibonacci hash table"]
    B -->|Insert / delete| D["Mutate Layer 1"]
    B -->|Lower bound| E{"Is ordered index dirty?"}
    D --> F["Mark Layer 2 dirty"]
    F --> G["Mutation result"]
    E -->|Yes| H["Extract live keys, sort, rebuild radix offsets"]
    E -->|No| I["Layer 2: radix-prefix sorted array"]
    H --> I
    C --> J["Linear probe until match or empty slot"]
    J --> K["Found / not found"]
    I --> L{"Bucket size <= 16?"}
    L -->|Yes| M["Scan selected bucket"]
    L -->|No| N["Binary search inside bucket"]
    M --> O["Smallest key >= query, or -1"]
    N --> O
```

### Layer 1 — Exact Lookup

Layer 1 uses a contiguous `std::vector<uint32_t>` of power-of-two capacity. Unlike the baseline hash table, KILAT v2 does not maintain a separate array of slot states or tombstones.

The hash function multiplies the key by a Fibonacci-style constant using 32-bit arithmetic, then selects the high bits to identify the home slot:

```cpp
static inline size_t homeSlot(uint32_t x, int sBits) {
    return static_cast<uint32_t>(x * 0x9e3779b1U) >> sBits;
}
```

Key properties:

- **Single-array storage:** one 32-bit key per table slot.
- **Linear probing:** resolves collisions by searching neighboring slots.
- **Controlled load:** capacity is selected around two slots per key and grows when an insertion would exceed the 50% load threshold.
- **Empty marker:** `UINT32_MAX` represents an empty slot; the actual maximum key is supported separately through `hasMaxKey`.
- **Backward-shift deletion:** repairs the probe chain after removing a key without leaving tombstones.

#### Exact Lookup Pseudocode

```text
CONTAINS(key):
    if key equals EMPTY:
        return hasMaxKey

    i = fibonacciHash(key)

    repeat:
        if table[i] equals key:
            return true
        if table[i] equals EMPTY:
            return false
        i = (i + 1) AND mask
```

### Layer 2 — Ordered Lookup

Layer 2 contains a sorted vector of live keys and a radix-prefix offset array.

| Component | Implementation |
|---|---|
| Sorted data | Contiguous ascending vector of live keys |
| Radix hint bits | 12 |
| Number of buckets | 4,096 |
| Offset entries | 4,097, including the final boundary |
| Small-bucket threshold | 16 keys |
| Large-bucket handling | Binary search within the selected bucket |
| Maintenance | Lazy rebuilding after successful mutations |

The radix-prefix hints use a base key and a shift calculated from the current span of live keys. A query is mapped to a bucket, narrowing the ordered search to a small subrange.

The ordered operation `lowerBound(query)` returns the smallest live key **greater than or equal to** the provided query, or `-1` when no such key exists.

For example, with the keys `1024`, `2048`, and `3072`:

| Operation | Result |
|---|---:|
| `contains(2048)` | `true` |
| `contains(2049)` | `false` |
| `lowerBound(2049)` | `3072` |
| `lowerBound(4000)` | `-1` |

### Backward-Shift Deletion and Lazy Rebuild

When a key is deleted, the algorithm shifts eligible entries backward along the circular probe chain. This avoids the accumulation of tombstones while preserving reachability during subsequent searches.

A successful insertion or deletion sets `orderedDirty = true`. The next ordered lookup:

1. Scans the hash table to extract live keys.
2. Sorts the extracted keys.
3. Recalculates the radix-prefix offsets.
4. Marks the ordered index clean.
5. Executes the requested ordered lookup.

This design avoids immediate ordered-index maintenance during a batch of exact-only updates. The trade-off is that the first ordered query after a mutation may incur an expensive rebuild.

### Original Contribution

Fibonacci hashing, linear probing, backward-shift deletion, radix partitioning, sorted arrays, and binary search are established algorithmic techniques. The project contribution is their **specific two-layer composition, maintenance policy, implementation, and empirical evaluation** for the warehouse inventory scenario.

The term *proposed algorithm* is not intended to claim that these underlying techniques or the general combination are globally unprecedented.

## Algorithm Complexity

Let:

- `n` = number of live keys
- `U` = size of the possible ID universe
- `C` = hash table capacity
- `B` = fixed number of radix buckets (4,096)

| Algorithm | Exact lookup | Ordered lookup | Insert / delete | Space |
|---|---|---|---|---|
| Linear array | O(n) worst case | O(n) scan | Append amortized O(1) for known-new key; delete O(n) | O(n) |
| Sorted binary array | O(log n) | O(log n) | O(n) shifts | O(n) |
| Hash table | Expected O(1), worst O(n) | Not implemented | Expected O(1), worst O(n) | O(C) |
| DAT | O(1) | Not implemented | O(1) within allocated universe | O(U) |
| AVL tree | O(log n) | O(log n) | O(log n) | O(n) |
| **KILAT v2** | **Expected O(1), worst O(n)** | **Clean: O(log n) worst case; dirty: rebuild + lookup** | **Expected/amortized O(1); worst O(n)** | **O(C + n + B)** |

For a dirty ordered index, rebuild complexity is **O(C + n log n + B)**: scan the occupied hash representation, sort the keys, then update the radix offsets. Since the bucket count is fixed and capacity is controlled relative to live keys during normal growth, the structure targets space proportional to stored keys rather than the maximum numeric ID. Deletion does not shrink the hash allocation automatically.

Expected hash performance depends on load and collision distribution. Backward shifting can scan a long cluster, and insertion may trigger a full rehash. KILAT v2 is therefore not guaranteed to perform every operation in O(1).

## Dataset and Experimental Methodology

### Workload Configuration

The benchmark generates its own synthetic data in `makeWorkload()`.

| Parameter | Value |
|---|---:|
| Inventory IDs | 16,384 |
| Query count | 100,000 |
| Successful queries | 75,000 (75%) |
| Unsuccessful queries | 25,000 (25%) |
| Successful query distribution | Zipf |
| Zipf theta | 1.10 |
| Miss distribution | Uniform over ranks |
| ID stride | 1,024 |
| Maximum initial key | 16,777,216 |
| Random seed | 20261207 |
| Dynamic replacements | 1,024 delete/insert pairs |
| Timing rounds | 7 |
| Timing statistic | Median |

Initial inventory keys are generated as:

```text
ID(i) = 1024 × i, for i = 1, 2, ..., 16384
```

The keys are shuffled using MT19937. Successful queries sample ranks from a normalized Zipf distribution, where the probability of accessing rank `r` is proportional to `1 / r^theta`. Misses are generated as `ID(i) + 1` for uniformly sampled ranks, ensuring they are absent from the initial inventory. The combined query sequence is shuffled and reused for all algorithms.

The fixed stride creates a sparse key universe: the initial 16,384 keys occupy only about **0.098%** of the numeric range. This is useful for investigating memory efficiency, but it is not representative of every real warehouse identifier distribution.

### Benchmark Scenarios

| Test | Operation | Metric |
|---|---|---|
| T1 | 100,000 exact-match requests for every algorithm | Work units, median batch time, hits, misses |
| T2 | 100,000 lower-bound requests for supported algorithms | Work units, median batch time |
| T3 | 1,024 delete/insert replacement pairs | Median dynamic batch time |
| T4 | Structure memory estimation | Bytes and KiB |
| T5 | Actual process RSS measurement | Resident-memory delta in isolated Linux child processes |
| T6 | Correctness validation | Expected hit totals and per-query ordered-result checks |

Work units count algorithm-specific operations, such as inspected keys, probes, nodes, cache entries or page accesses. They are **not equivalent CPU instructions**. Timings use `std::chrono::steady_clock`; initial index construction is excluded from lookup timing. Cache state may warm across repeated timing rounds.

## Benchmark Results

The following values are from the project group's supplied Linux terminal benchmark of the revised source code. They are a **recorded run**, not guaranteed runtime targets. Hardware, compiler flags, caching, and OS conditions can change elapsed times and RSS. 

### 1. Exact Lookup Performance

**16,384 keys — 100,000 requests — 75% hits**

| Algorithm | Work units | Median time (ms) | Hits | Misses |
|---|---:|---:|---:|---:|
| Linear Search | 1,036,912,742 | 3,545.66 | 75,000 | 25,000 |
| Binary Search | 1,355,168 | 9.76 | 75,000 | 25,000 |
| Hash Table | 167,724 | 2.74 | 75,000 | 25,000 |
| Direct Address | 100,000 | 1.46 | 75,000 | 25,000 |
| AVL Tree | 1,386,446 | 9.07 | 75,000 | 25,000 |
| CHORD-Cache | 2,980,334 | 18.94 | 75,000 | 25,000 |
| PBI | 200,000 | 2.24 | 75,000 | 25,000 |
| AURA | 2,762,527 | 25.28 | 75,000 | 25,000 |
| **KILAT v2** | **148,900** | **1.65** | **75,000** | **25,000** |

KILAT v2 achieves:

- **83.09% lower elapsed time** and **89.01% fewer counted work units** than Binary Search.
- **39.78% lower elapsed time** and **11.22% fewer counted work units** than the baseline Hash Table.
- An average of **1.489 probes per query** in this scenario.

DAT remains the fastest exact-match candidate at 1.46 ms. KILAT v2 ranks second in exact-lookup time while also supporting ordered lookup and reducing memory substantially relative to DAT.

### 2. Ordered Lookup — Lower Bound

| Algorithm | Work units | Median time (ms) |
|---|---:|---:|
| Binary Array | 1,416,095 | 15.399 |
| AVL | 1,446,951 | 10.114 |
| CHORD | 1,446,951 | 9.613 |
| PBI | 351,578 | 3.677 |
| **KILAT v2** | **252,617** | **3.600** |

KILAT v2 achieves **76.62% lower elapsed time** and **82.16% fewer counted work units** than the Binary Array. It is the fastest measured clean ordered index in this run.

PBI is close at 3.677 ms; the approximately 2.09% elapsed-time difference may fall within run-to-run variance. The benchmark does not measure the first ordered query after a mutation.

### 3. Dynamic Inventory Replacement

**1,024 pairs of deletion and insertion — 2,048 individual operations**

| Algorithm | Median batch time (µs) |
|---|---:|
| Sorted Array | 779.47 |
| Hash | 53.42 |
| DAT | 15.52 |
| AVL | 800.20 |
| CHORD | 1,183.30 |
| PBI | 203.65 |
| AURA | 431.72 |
| **KILAT v2** | **67.32** |

KILAT v2 reduces the measured replacement time by **91.36%** compared with Sorted Array. However, both DAT and the baseline Hash Table are faster for this particular update batch.

> **Important:** KILAT v2 updates Layer 1 and marks the ordered Layer 2 dirty during this test. The reported 67.32 µs does **not** include the cost of rebuilding Layer 2 on a later ordered request.

### 4. Structure Memory Estimation

| Algorithm | Bytes | KiB |
|---|---:|---:|
| Linear Array | 65,536 | 64.00 |
| Binary Array | 65,536 | 64.00 |
| Hash | 163,840 | 160.00 |
| DAT | 16,777,218 | 16,384.00 |
| AVL | 393,216 | 384.00 |
| CHORD | 1,149,320 | 1,122.38 |
| PBI | 925,708 | 904.01 |
| AURA | 1,642,312 | 1,603.82 |
| **KILAT v2** | **212,996** | **208.00** |

KILAT v2 memory breakdown:

| Component | Calculation | Bytes |
|---|---|---:|
| Primary hash table | 32,768 slots × 4 bytes | 131,072 |
| Ordered key vector | 16,384 keys × 4 bytes | 65,536 |
| Radix-prefix offsets | 4,097 offsets × 4 bytes | 16,388 |
| **Total estimated allocation** | | **212,996** |

The proposed algorithm consumes approximately **98.73% less estimated structure memory than DAT**, but **30.00% more than the Hash baseline** because it maintains an ordered representation. Structure memory estimates may exclude allocator metadata and some container overhead.

### 5. Actual Process RSS Memory

RSS (Resident Set Size) is sampled through `/proc/self/statm` in isolated child processes using Linux `fork()`. The benchmark records the resident-memory change while a newly constructed index remains alive.

| Algorithm | RSS delta (KiB) |
|---|---:|
| Linear | 320.00 |
| Binary | 320.00 |
| Hash | 420.00 |
| DAT | 16,772.00 |
| AVL | 772.00 |
| CHORD | 1,960.00 |
| PBI | 1,428.00 |
| AURA | 2,472.00 |
| **KILAT v2** | **516.00** |

KILAT v2 uses approximately **96.92% less measured RSS delta than DAT**. It uses approximately **22.86% more than Hash**. RSS deltas are not the same as total process memory or structure allocation; page granularity, allocator behavior, and operating-system accounting affect the result.

### Performance Summary

| Metric | KILAT v2 | Comparison |
|---|---:|---|
| Exact lookup | **1.65 ms** | 83.09% below Binary; 39.78% below Hash |
| Exact lookup work | **148,900** | 89.01% below Binary |
| Ordered lookup | **3.600 ms** | 76.62% below Binary Array |
| Dynamic replacement | **67.32 µs** | 91.36% below Sorted Array; rebuild deferred |
| Estimated structure memory | **208.00 KiB** | 98.73% below DAT |
| RSS delta | **516.00 KiB** | 96.92% below DAT |

All percentage reductions use the measured baseline in the same workload:

```text
Reduction (%) = (Baseline - KILAT v2) / Baseline × 100
```

## Correctness Validation

The supplied benchmark produced:

```text
Expected hits : 75000
Linear hits   : 75000
Binary hits   : 75000
Hash hits     : 75000
DAT hits      : 75000
AVL hits      : 75000
CHORD hits    : 75000
PBI hits      : 75000
AURA hits     : 75000
KILAT v2 hits : 75000

CORRECTNESS: PASS
```

For exact lookup, the final validation checks **aggregate hit totals** against the expected 75,000 hits. A matching total is necessary but not sufficient to prove every individual membership response correct, because false positives and false negatives could cancel out.

For ordered lookup, the program compares every result from AVL, CHORD, PBI, and KILAT v2 with a reference binary-search result on the sorted keys. A mismatch produces an error.

Dynamic replacement timings do not independently assert all post-mutation membership and ordered results. More comprehensive invariant and randomized mutation testing is recommended.

## Getting Started

### Prerequisites

- Linux (Ubuntu, Debian, Pop!_OS, or similar)
- GCC/G++ with C++17 support
- Terminal access
- Linux `/proc/self/statm`, `fork()`, and related POSIX functionality for the RSS measurement

The benchmark uses the C++ standard library and Linux/POSIX system headers. No third-party packages, databases, or additional datasets are required.

On Windows, WSL2 with a Linux distribution is recommended. Native Windows or macOS builds require changes to the Linux-specific RSS measurement code.

### 1. Prepare the repository

Recommended repository layout:

```text
warehouse-inventory-kilat-v2/
├── README.md
└── alogoritma.cpp
```

Upload the supplied C++ file as `alogoritma.cpp`. If its downloaded name is `alogoritma(1).cpp`, rename it for simplicity or use the alternate command below.

From the terminal, navigate into your cloned/downloaded repository.

### 2. Install the compiler (Ubuntu / Debian)

```bash
sudo apt update
sudo apt install build-essential
g++ --version
```

### 3. Compile the benchmark

```bash
g++ -std=c++17 -O2 alogoritma.cpp -o warehouse_benchmark
```

If keeping the original filename:

```bash
g++ -std=c++17 -O2 "alogoritma(1).cpp" -o warehouse_benchmark
```

The `-O2` flag enables common compiler optimizations. This is a suggested reproducible compilation command; the exact build flags of the original recorded run were not supplied.

### 4. Run the benchmark

```bash
./warehouse_benchmark
```

To retain terminal results:

```bash
./warehouse_benchmark | tee benchmark_results.txt
```

The program may take several seconds or longer because the Linear Search baseline performs a large number of comparisons.

### 5. Understand the output

The program prints six sections:

```text
WAREHOUSE INVENTORY INDEX BENCHMARK C++17

1. EXACT LOOKUP PERFORMANCE
2. ORDERED LOOKUP - LOWER BOUND
3. DYNAMIC REPLACEMENT
4. STRUCTURE MEMORY ESTIMATION
5. ACTUAL PROCESS RSS MEMORY
6. FINAL CORRECTNESS VALIDATION

BENCHMARK FINISHED
```

A successful supplied run reports `CORRECTNESS: PASS`. Your measured times and RSS can differ from the values in this README.

### 6. Configure a different experiment

There are no command-line parameters in the current implementation. Modify the constants near the top of `alogoritma.cpp`, then recompile:

```cpp
constexpr uint32_t N = 16384;
constexpr uint32_t QUERY_COUNT = 100000;
constexpr uint32_t STRIDE = 1024;

constexpr double HIT_RATE = 0.75;
constexpr double ZIPF_THETA = 1.10;
```

When changing the experiment, keep the product of `N * STRIDE` and generated replacement IDs within the `uint32_t` range. Choose a stride that keeps the adjacent miss keys absent (the generator assumes `STRIDE > 1`). Very large ID ranges may exceed available memory for DAT and PBI. Adjust workloads and repeat benchmark runs when evaluating scalability.

## Source Code Organization

The current implementation is a single C++17 translation unit containing approximately 2,664 lines.

| Section | Source code area |
|---|---|
| Constants and workload | Lines 47–178, including `makeWorkload()` |
| Timing and standard baselines | Lines 180–744 |
| CHORD-Cache, PBI, AURA | Lines 745–1525 |
| Proposed KILAT v2 | Lines 1527–1737, class `KILATv2Index` |
| Linux RSS measurement | Lines 1739–1813 |
| Output formatting and benchmark orchestration | Lines 1814–2664, including `main()` |

Relevant KILAT v2 methods:

| Method | Responsibility |
|---|---|
| `contains(uint32_t, uint64_t&)` | Exact key membership and probe counting |
| `insert(uint32_t)` | Insert a unique key and mark ordering dirty |
| `remove(uint32_t)` | Remove a key and repair the probe chain |
| `lowerBound(uint32_t, uint64_t&)` | Find the smallest key at least as large as the query |
| `bytes()` | Estimate structure allocation in bytes |
| `rebuildOrdered()` | Reconstruct the derived sorted/radix representation when required |
| `grow()` | Expand and rehash the primary table |

## Critical Evaluation and Trade-offs

| Requirement | Recommended candidate for the tested context | Rationale |
|---|---|---|
| Fastest measured bounded exact lookup | DAT | Lowest time and work, but large sparse-universe allocation |
| Exact-only lookup with sparse IDs | Hash Table | Lower memory and faster updates than KILAT v2 in this run |
| Predictable logarithmic updates and ordering | AVL Tree | No deferred rebuild, logarithmic worst-case operations |
| Sparse IDs + frequent exact lookup + ordered access + batched updates | **KILAT v2** | Strong combined performance and compact memory |
| Persistent database records | Database index (future integration) | Durability, transactions, and full record retrieval are outside this benchmark |
| Alphanumeric SKU prefix queries | String index / Trie (future extension) | KILAT v2 currently uses numeric keys only |

### Known limitations

- Hash collisions and clustered keys can degrade exact lookup and deletion.
- The ordered representation may need costly rebuilding after mutation.
- The current test measures one main dataset size and a regularly spaced sparse key pattern.
- Zipf popularity is correlated with numeric rank; actual warehouse requests may differ.
- Build time, variability, mixed-operation latency, and post-update validation are not fully benchmarked.
- Timing and work units cannot be treated as portable hardware instruction counts.
- The project does not implement complete item records, SKU strings, transactions, concurrency, persistence, or a production warehouse workflow.
- The nine candidates are specific implementations under one controlled workload; the results do not prove universal superiority or global algorithmic novelty.

## Future Development

- [ ] Validate every exact-match answer individually against an independent oracle.
- [ ] Verify ordered and exact results after randomized replacement sequences.
- [ ] Benchmark interleaved insert/delete/lower-bound workloads, including the first query after a lazy rebuild.
- [ ] Measure build time, latency distributions, and run-to-run variability.
- [ ] Test multiple dataset sizes, random sparse IDs, dense IDs, and uniform query popularity.
- [ ] Evaluate memory after table growth and repeated deletion.
- [ ] Extend key-only indexing to record IDs, stock quantities, and storage locations.
- [ ] Evaluate string SKUs, database-backed persistence, and concurrent requests.
- [ ] Evaluate using approved real warehouse data.

## Conclusion

KILAT v2 is the proposed final design for the tested sparse-ID warehouse inventory workload. It combines a compact exact-match hash representation with a lazily maintained ordered index.

The recorded experiment demonstrates a strong balance of exact-search speed, ordered lookup efficiency, and memory use. DAT remains faster in exact lookup and replacement, and Hash requires less memory. KILAT v2 is therefore selected **conditionally**, based on the need to support both exact and ordered operations rather than win every individual metric.

The project demonstrates the DSA engineering process: identifying a real-world problem, understanding existing algorithms, designing alternatives, implementing a proposed solution, measuring its behavior, and critically evaluating its strengths and weaknesses.

## References

- Cormen, T. H., Leiserson, C. E., Rivest, R. L., & Stein, C. (2022). *Introduction to Algorithms* (4th ed.). MIT Press.
- Sedgewick, R., & Wayne, K. (2011). *Algorithms* (4th ed.). [Chapter 3: Searching](https://algs4.cs.princeton.edu/30searching/).
- Chen, D. (2015). [Online Retail Dataset](https://archive.ics.uci.edu/dataset/352/online+retail). UCI Machine Learning Repository. Domain context only; raw dataset records are not used in the benchmark.
- Project group. *Warehouse Inventory Optimization: KILAT v2*. Final Exam report and supplied C++17 benchmark results, December 2026.

## Project Information

| Information | Details |
|---|---|
| Course | Data Structure & Algorithm (DSA) |
| Project | Final Exam — Warehouse Inventory Optimization |
| Proposed algorithm | KILAT v2 (Key-Indexed Line-packed Adaptive Table) |
| Class | IT N 2025 |
| Group | Febrian, Heru, Fauzan |
| Lecturer | Mr. Wan Sen |
| Language | C++17 |
| Environment | Linux |
| Date | December 2026 |

Developed as an academic comparative benchmarking project.
