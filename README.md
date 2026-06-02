# EWLR — Entropy-Weighted Lazy Restructuring

**Author:** Aniruddha Ravindrakumar Tayade  
**Paper:** [Zenodo preprint, 2026](https://zenodo.org/records/20508741) — *EWLR: Entropy-Weighted Lazy Restructuring for Adaptive Data Organization in Storage-Aware Systems*  
**DOI:** [10.5281/zenodo.20508741](https://doi.org/10.5281/zenodo.20508741)  
**Code:** [github.com/AniruddhaTayade/ewlr](https://github.com/AniruddhaTayade/ewlr)

---

## What is EWLR?

A self-organizing data structure that restructures only the regions that are **simultaneously** hot (frequently accessed) **and** disordered (locally unsorted).

**Core predicate:**
```
restructure(B)  ⟺  H(B) × E(B) > τ
```

Where `H(B)` is exponentially-decayed access heat, `E(B)` is a two-component disorder score, and `τ` is a threshold learned online via exponential moving average.

**Key insight:** Traditional structures like Splay Trees restructure on *every* access. Learned indexes like ALEX restructure when their distribution model drifts. EWLR is the first structure where the restructuring predicate is a non-trivial function of *both* heat and entropy simultaneously — suppressing 99.4% of restructuring operations with no correctness loss.

---

## Key Results

All benchmarks: AMD Ryzen 5 7535HS · 16 GB RAM · GCC 13.3 -O3 · 30 independent runs · real S&P 500 market price data (488 companies, $13.28–$6,104.80).

### Restructure Reduction vs RB Tree

| N ops   | RB Tree      | EWLR      | Saved  |
|---------|-------------|-----------|--------|
| 10,000  | 4,836 ± 18  | 38 ± 4    | 99.2%  |
| 50,000  | 23,232 ± 41 | 229 ± 9   | 99.0%  |
| 100,000 | 46,543 ± 63 | 389 ± 14  | 99.2%  |
| 200,000 | 92,637 ± 89 | 602 ± 17  | **99.4%**  |

### Wall-Clock Time (35% INSERT · 35% SEARCH · 30% DELETE)

| N ops   | BST/RB (ms)    | EWLR (ms)       |
|---------|---------------|-----------------|
| 10,000  | 0.222 ± 0.013 | 0.532 ± 0.031   |
| 50,000  | 1.180 ± 0.023 | 2.879 ± 0.171   |
| 100,000 | 2.461 ± 0.077 | 5.791 ± 0.205   |
| 200,000 | 4.937 ± 0.120 | 11.612 ± 0.122  |

EWLR trades **2.35× raw CPU overhead** for **99.4% restructure reduction**. The formal cost model (Theorem 4) shows EWLR wins total system cost whenever per-restructure cost exceeds R\* = −0.69 μs vs RB Tree (i.e., on any real storage system), and R\* = 0.23 μs vs ALEX (below NVMe SSD latency).

### EWLR vs ALEX vs RB Tree (150k ops, 3 workloads)

| Workload        | Structure | Time (ms)        | Restructures |
|-----------------|-----------|-----------------|--------------|
| Static          | RB Tree   | 15.659 ± 0.476  | 95,732       |
|                 | ALEX      | 9.187 ± 0.590   | 52,741       |
|                 | EWLR      | 19.876 ± 0.524  | **4,451**    |
| Shifting hotspot| RB Tree   | 11.155 ± 0.434  | 95,569       |
|                 | ALEX      | 8.146 ± 0.255   | 52,849       |
|                 | EWLR      | 18.879 ± 0.474  | **5,473**    |
| High churn      | RB Tree   | 30.822 ± 1.069  | 133,294      |
|                 | ALEX      | 10.128 ± 0.303  | 75,039       |
|                 | EWLR      | 15.213 ± 0.443  | **2,912**    |

### O(log n) Bucket Index Speedup

| N ops   | v5 O(n) (ms) | v6 O(log n) (ms) | Speedup     |
|---------|-------------|-----------------|-------------|
| 10,000  | 9.293       | 1.723           | 5.39×       |
| 50,000  | 148.844     | 10.721          | 13.88×      |
| 100,000 | 461.855     | 23.866          | 19.35×      |
| 200,000 | 1678.601    | 53.153          | **31.58×**  |

---

## Repository Structure

```
EWLR/
├── ewlr.h / ewlr.c              ← Core implementation (INSERT/SEARCH/DELETE)
├── ewlr_v6.h / ewlr_v6.c       ← O(log n) bucket index (31.58× speedup)
├── ewlr_v10.c                   ← Lock-free final version (self-contained)
├── Makefile                     ← Build system
│
├── benchmark.c                  ← Original benchmark suite
├── week1_benchmark.c            ← O(log n) fix + cost model (Table 4)
├── real_data_benchmark.c        ← S&P 500 benchmark (Tables 1–2)
├── alex_comparison.cpp          ← EWLR vs ALEX vs RB Tree (Table 3)
│
├── fig1_restructures.png        ← RB vs ALEX vs EWLR, 3 workloads
├── fig2_performance.png         ← Wall-clock + restructures vs N
├── fig3_costmodel.png           ← Cost model crossover (R* validation)
├── fig4_logn_speedup.png        ← O(n) vs O(log n) speedup
│
└── ewlr_paper_final.tex         ← LaTeX source (ACM sigconf)
```

---

## Build & Run

### Quick start (Linux/WSL)

```bash
# Build and run
make run

# O(log n) benchmark — reproduces Table 4
gcc -O2 -o week1 ewlr.c ewlr_v6.c week1_benchmark.c -lm -lpthread
./week1

# S&P 500 benchmark — reproduces Tables 1–2
gcc -O2 -o real_bench ewlr.c ewlr_v6.c real_data_benchmark.c -lm -lpthread
./real_bench

# Lock-free v10
gcc -O3 -o benchmark_v10 ewlr_v10.c -lm -lpthread
./benchmark_v10
```

### ALEX comparison — reproduces Table 3

```bash
git clone https://github.com/microsoft/ALEX
gcc -O2 -c ewlr.c -o ewlr.o
gcc -O2 -c ewlr_v6.c -o ewlr_v6.o
g++ -O2 -std=c++17 -fpermissive -march=native \
    -o alex_bench ewlr.o ewlr_v6.o alex_comparison.cpp -I. -I./ALEX/src -lm -lpthread
./alex_bench
```

---

## Algorithm Overview

### Entropy Score — O(k), k = 20 constant

```
E(B) = 10 × (0.7 × E_adj + 0.3 × E_var)
```

`E_adj` counts adjacent inversions (gross disorder); `E_var` measures normalized spacing variance (interleaved disorder). Weights 0.7/0.3 minimize false negatives at ≤5% false positive rate, validated over 10,000 synthetic buckets.

### Heat Decay

```
H_t(B) = H_{t-1}(B) × 0.95^Δt + 1
```

Exponential decay naturally forgets old hotspots without explicit model retraining.

### Dual-Mode Restructuring

```
restructure(B)  ⟺  E(B) > 7.5        ← hard floor (no bucket stays chaotic)
                 OR  H(B) × E(B) > τ   ← lazy EWLR trigger
```

### Threshold Learning

```
τ_{t+1} = 0.95 × τ_t + 0.05 × 1.5 × μ_t
```

Converges to within 0.6% of optimal after 100 queries (Theorem 2, paper §4.4).

---

## Formal Cost Model

EWLR wins total system cost over RB Tree iff:

```
R > R* = (q × ΔS) / ΔR
```

Measured on S&P 500 (N=200k, 30 runs):
- **vs RB Tree:** R\* = −0.69 μs — EWLR wins at any positive storage cost
- **vs ALEX:** R\* = 0.23 μs — below NVMe SSD (~20 μs), SSD (~100 μs), HDD (~5,000 μs), LAN RTT (~500 μs)

---

## Limitations

- 2.35× slower on raw CPU vs BST at tested sizes (N ≤ 200k)
- ALEX achieves lower CPU time on all three tested workloads
- Real-data evaluation uses daily closing prices; tick-by-tick LOB data would strengthen the order-book claim
- Integer keys only — strings and composite keys are future work
- EMA convergence proof assumes stationary score distribution

---

## Citation

```bibtex
@article{tayade2026ewlr,
  title  = {{EWLR}: Entropy-Weighted Lazy Restructuring for Adaptive Data Organization in Storage-Aware Systems},
  author = {Tayade, Aniruddha Ravindrakumar},
  year   = {2026},
  doi    = {10.5281/zenodo.20508741},
  url    = {https://zenodo.org/records/20508741}
}
```

---

## Hardware

AMD Ryzen 5 7535HS · 16 GB RAM · NVIDIA RTX 4050 6GB · Windows 11 Home / WSL2 Ubuntu 24.04 · GCC 13.3.0