# ArchBench v2.0 — CPU Microbenchmark & Cache Hierarchy Analyzer

[![CI](https://github.com/YOUR_USERNAME/archbench/actions/workflows/ci.yml/badge.svg)](.github/workflows/ci.yml)
![C11](https://img.shields.io/badge/C-11-blue.svg)
![Python](https://img.shields.io/badge/Python-3.10%2B-3776AB.svg)
![License](https://img.shields.io/badge/License-MIT-green.svg)

A cross-platform **C11 + Python** microbenchmark suite that empirically measures **ABI calling conventions**, **true struct pass-by-value copy overhead**, **C array-to-pointer decay**, **L1–L2–L3–DRAM cache latency cliffs**, **cache-line spatial locality**, and **stack frame growth** across compiler optimization levels (`-O0`, `-O2`, `-O3`).

Includes automated JSON/CSV exports, `matplotlib` charts, C unit tests, GitHub Actions CI, and a **zero-dependency interactive SVG dashboard** that works completely offline.

---

## Why v2.0? (Coursework → Resume-Grade Upgrade)

| Dimension | v1.0 (Original Coursework) | v2.0 (ArchBench) |
|---|---|---|
| **Timing resolution** | `clock()` (~1–15 ms on Windows) | `QueryPerformanceCounter` / `clock_gettime(CLOCK_MONOTONIC)` (**ns**) + serialized x86-64 `lfence; rdtsc` (**cycles/op**) |
| **Core stability** | Unpinned process (hybrid P/E-core drift) | Windows **thread CPU affinity pinning** (`--pin-core 0` default, `--no-pin` override) + `CPUID` brand detection |
| **Correctness & UB** | Signed `int` overflow UB in loop; discarded return value eliminated under `-O2` | Non-overflowing `uint64_t` accumulator, `noipa` attributes, and inline asm compiler barriers |
| **Value vs. Reference** | `int arr[]` vs `int *arr` (both pointers in C!) | True aggregate pass-by-value across **16 B – 4 KB structs** + explicit **array decay myth-buster** |
| **Memory hierarchy** | Fixed `ARRAY_SIZE = 5` (20 B, fits in 1 cache line) | **Sattolo random cyclic pointer chase** (4 KB → 32 MB, ns & cycles/hop) + **stride bandwidth sweep** (4 B → 512 B) |
| **Statistics** | Single run, no warmup | Warmup + multi-trial **mean, median, stddev, p95, CV%, 95% CI** |
| **Compiler analysis** | Single unoptimized build | Automated **`-O0` / `-O2` / `-O3`** matrix build, run & aggregation |
| **Automation & UI** | Interactive `scanf`, fragile `system("python ...")`, flat `.txt` | CLI flags (`--trials`, `--iters`, `--pin-core`, `--no-pin`, `--quick`, `--out`, `--csv`), `Makefile`, unit tests, CI, offline SVG dashboard |

---

## Architecture

```text
src/
  timer.h          # Cross-platform QPC / clock_gettime + serialized lfence+rdtsc + compiler barriers
  stats.h          # Mean, median, stddev, min, max, p95, CV%, 95% CI
  archbench.c      # C11 benchmark engine (ABI, array decay, pointer chase, stride, stack probe, CPUID)
tests/
  test_stats.c     # Standalone C unit tests (statistics & monotonic timer)
scripts/
  run_suite.py     # Multi-optimization (-O0/-O2/-O3) builder, runner, JSON/CSV & chart pipeline
dashboard/
  index.html       # Zero-dependency interactive SVG dashboard (embedded snapshot + JSON upload)
results/
  combined_results.json
  combined_calling_conventions.csv
  charts/          # Generated PNG plots
legacy/            # Original v1.0 coursework files (preserved for reference)
```

---

## Quickstart

### Prerequisites
- C compiler: GCC (MinGW-w64 / Linux) or Clang
- Python 3.10+ (`pip install matplotlib` optional, for PNG charts)

### 1. Run C Unit Tests
```bash
gcc -std=c11 -Wall -Wextra -Wpedantic -O1 tests/test_stats.c -o build/test_stats -lm
./build/test_stats
```

### 2. Run Full Multi-Optimization Suite (`-O0`, `-O2`, `-O3`)
Use `--clean` to remove temporary `build/` binaries and per-optimization files afterward so the folder stays GitHub-clean:
```bash
python scripts/run_suite.py --clean
```
Fast CI / smoke test:
```bash
python scripts/run_suite.py --quick --no-plots --clean
```

### 3. Open Interactive Dashboard
Open `dashboard/index.html` directly in any browser — it ships with the embedded benchmark snapshot and also lets you load any newly generated `results/combined_results.json`.

---

## Measured Benchmark Findings (`-O2`, 13th Gen Intel Core i7-13650HX, GCC 15.2.0, Core 0 pinned)

![Struct Value vs Pointer](results/charts/struct_value_vs_ptr.png)
![Cache Latency Sweep](results/charts/cache_latency_sweep.png)
![Stride Bandwidth](results/charts/stride_bandwidth.png)
![Opt Level Comparison](results/charts/opt_level_comparison.png)

### Key Measured Highlights (`-O2`, 15 trials, 2M base iterations)

| Experiment | Metric A | Metric B | Takeaway |
|---|---|---|---|
| **Struct 4 KB (value vs. `const T*`)** | `47.57 ns` (`133.3 cyc`) | `0.70 ns` (`2.0 cyc`) | **67.6x** penalty from caller-side copy |
| **Struct 1 KB (value vs. `const T*`)** | `18.97 ns` (`53.2 cyc`) | `0.64 ns` (`1.8 cyc`) | **29.9x** penalty |
| **Struct 256 B (value vs. `const T*`)** | `3.59 ns` (`10.1 cyc`) | `0.79 ns` (`2.2 cyc`) | **4.6x** penalty |
| **Cache latency (L1 → DRAM)** | `1.81–2.20 ns` (`5–6 cyc`, 4–32 KB) | `143.61 ns` (`402.6 cyc`, 32 MB) | **~65x** memory wall latency cliff |
| **Stride bandwidth (4 B → 512 B)** | `6.63 GB/s` (`0.60 ns/read`) | `0.45 GB/s` (`8.80 ns/read`) | **14.6x** useful bandwidth collapse |
| **Call stack probe** | Downward growth | `112 B/frame` (`-O2`) vs `128 B/frame` (`-O0`) | Optimized prologue shrinks stack frame |

> **Full dataset:** [results/combined_results.json](results/combined_results.json) &nbsp;|&nbsp; [results/combined_calling_conventions.csv](results/combined_calling_conventions.csv)

---

## Key Engineering Decisions

- **Serialized `RDTSC` (`lfence; rdtsc`)**: Prevents out-of-order execution from reordering the timestamp counter across loop boundaries. On modern Intel/AMD CPUs, `RDTSC` is an invariant-TSC (counts at nominal base clock rather than turbo frequency), so cycle figures are paired with wall-clock `QueryPerformanceCounter` / `CLOCK_MONOTONIC` nanoseconds.
- **Hybrid Core Affinity Pinning**: On Intel 13th Gen hybrid architectures (P-cores + E-cores), unpinned Windows threads migrate mid-run and inflate CV% (e.g., `struct_4KB_value` jumped from ~48 ns to ~169 ns unpinned). Pinning to Core 0 via `SetThreadAffinityMask` stabilized `struct_4KB_value` variance from `16–45%` down to **`3.4–5.4%` CV**.
- **ABI Nuance (Windows x64 vs. System V AMD64)**: Under Windows x64 ABI (used by MinGW), structs > 8 B are passed via hidden pointer to a caller-copied stack temporary. Under System V AMD64 ABI (Linux), structs > 16 B are copied onto the stack. Both incur linear copy overhead as struct size grows.
- **Defeating Hardware Prefetchers**: Cache latency sweeps use **Sattolo's algorithm** to construct a single random Hamiltonian cycle so every load depends on the prior load (zero MLP, minimal stride predictability), isolating true serial load-to-use latency across L1 → L2 → L3 → DRAM.
- **Note on Array Decay**: `int arr[]` and `int *arr` produce identical parameter-passing ABI in C; observed differences are minor loop/scheduling variance, not value-copying.

---

## Resume-Ready Bullet Points

> **ArchBench — CPU Microbenchmark & Cache Hierarchy Analyzer** | *C11, x86-64 RDTSC, CPUID, Python, Matplotlib, HTML/SVG*
> - Engineered a cross-platform C11 microbenchmark suite with `QueryPerformanceCounter`/`clock_gettime`, serialized `lfence; rdtsc` cycle counters, `CPUID` hardware detection, and Windows core-affinity pinning to stabilize measurements on hybrid P/E-core CPUs (cutting `struct_4KB_value` CV% from 44.9% to 3.4%).
> - Quantified aggregate pass-by-value overhead vs. `const T*` across 16 B–4 KB structs (**67.6x** penalty at 4 KB, 47.57 ns vs. 0.70 ns under `-O2`) and empirically demonstrated C array-to-pointer decay (`arr[]` vs. `*arr`).
> - Implemented Sattolo random cyclic pointer chasing (4 KB–32 MB) and stride sweeps (4 B–512 B) to expose a **~65x** L1→DRAM latency cliff (1.8–2.2 ns to 143.6 ns) and **14.6x** spatial-locality bandwidth drop (6.63 GB/s to 0.45 GB/s).
> - Automated `-O0`/`-O2`/`-O3` builds, statistical aggregation (median, p95, CV%, 95% CI), PNG charts, C unit tests, GitHub Actions CI, and an offline interactive SVG dashboard.

---

## Before Publishing to GitHub

1. Replace `YOUR_USERNAME` in the CI badge URL at the top of this file with your GitHub username.
2. Run `python scripts/run_suite.py --clean` on any new machine to regenerate charts and embed that machine's snapshot in `dashboard/index.html`.

---

## License

MIT — see [LICENSE](LICENSE).
