# EWLR — Entropy-Weighted Lazy Restructuring

**Author:** Aniruddha Ravindrakumar Tayade  
**Paper:** [arXiv preprint, 2026](https://arxiv.org/abs/PENDING) — *EWLR: Entropy-Weighted Lazy Restructuring for Adaptive Data Organization in Storage-Aware Systems*  
**Status:** Paper submitted to arXiv cs.DS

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

All benchmarks: AMD Ryzen 5 7535HS, 16GB RAM, GCC 13.3 -O3, 30 independent runs, real S&P 500 market price data (488 companies, $13.28–$6,104.80).

### Restructure Reduction vs RB Tree (S&P 500 workload)

| N ops   | RB Tree      | EWLR      | Saved  |
|---------|-------------|-----------|--------|
| 10,000  | 4,836 ± 18  | 38 ± 4    | 99.2%  |
| 50,000  | 23,232 ± 41 | 229 ± 9   | 99.0%  |
| 100,000 | 46,543 ± 63 | 389 ± 14  | 99.2%  |
| 200,000 | 92,637 ± 89 | 602 ± 17  | 99.4%  |

### Wall-Clock Time (35% INSERT, 35% SEARCH, 30% DELETE)

| N ops   | BST/RB (ms)       | EWLR (ms)          |
|---------|------------------|--------------------|
| 10,000  | 0.222 ± 0.013    | 0.532 ± 0.031      |
| 50,000  | 1.180 ± 0.023    | 2.879 ± 0.171      |
| 100,000 | 2.461 ± 0.077    | 5.791 ± 0.205      |
| 200,000 | 4.937 ± 0.120    | 11.612 ± 0.122     |

EWLR trades 2.35× raw CPU overhead for 99.4% restructure reduction. The formal cost model (Theorem 4 in the paper) shows EWLR wins total system cost whenever per-restructure cost exceeds R* = −0.69 μs vs RB Tree (i.e., on any real storage system), and R* = 0.23 μs vs ALEX (below NVMe SSD latency).

### O(log n) Bucket Index Speedup

| N ops   | v5 O(n) (ms) | v6 O(log n) (ms) | Speedup |
|---------|-------------|-----------------|---------|
| 10,000  | 9.293       | 1.723           | 5.39×   |
| 50,000  | 148.844     | 10.721          | 13.88×  |
| 100,000 | 461.855     | 23.866          | 19.35×  |
| 200,000 | 1678.601    | 53.153          | 31.58×  |

---

## Repository Structure

```
EWLR/
│
├── C Implementation (production)
│   ├── ewlr.h                    ← Core header (bucket struct, API)
│   ├── ewlr.c                    ← Base implementation (INSERT/SEARCH/DELETE)
│   ├── ewlr_v6.h / ewlr_v6.c    ← O(log n) bucket index (31.58× speedup)
│   ├── ewlr_v10.c                ← Lock-free final version (self-contained)
│   └── Makefile                  ← Build system
│
├── Benchmarks (C)
│   ├── benchmark.c               ← Original benchmark suite
│   ├── week1_benchmark.c         ← O(log n) fix + cost model validation
│   ├── real_data_benchmark.c     ← S&P 500 benchmark (produces paper tables)
│   └── alex_comparison.cpp       ← EWLR vs ALEX vs RB Tree (C++)
│
├── Python (algorithm evolution)
│   ├── ewlr.py                   ← v1: proof of concept, O(n²) entropy
│   ├── ewlr_v2.py                ← v2: O(n) entropy approximation (165× faster)
│   ├── ewlr_v3.py                ← v3: thread safety + entropy cache + heat decay
│   ├── ewlr_v4.py                ← v4: dual-mode (lazy + hard floor guarantee)
│   └── ewlr_coldstart.py         ← v5: Bayesian cold start (Dirichlet-Multinomial)
│
├── Research Python
│   ├── ewlr_theory.py            ← Formal novelty/complexity proofs in Python
│   ├── ewlr_benchmarks.py        ← vs Skip List, RB Tree, B+ Tree
│   ├── ewlr_killer.py            ← Killer use case discovery
│   └── ewlr_expensive_restructure.py  ← Storage-aware cost model
│
├── Figures (paper, 30-run Ryzen 5 7535HS data)
│   ├── fig1_restructures.png     ← RB vs ALEX vs EWLR, 3 workloads
│   ├── fig2_performance.png      ← Wall-clock + restructures vs N
│   ├── fig3_costmodel.png        ← Cost model crossover (R* validation)
│   └── fig4_logn_speedup.png     ← O(n) vs O(log n) speedup
│
└── Paper
    └── ewlr_paper_final.tex      ← LaTeX source (ACM sigconf)
```

---

## Build & Run

### Quick start (C, Linux/WSL)

```bash
# Build and run the original benchmark
make run

# O(log n) benchmark (produces Table 4 from paper)
gcc -O2 -o week1 ewlr.c ewlr_v6.c week1_benchmark.c -lm -lpthread
./week1

# Real S&P 500 benchmark (produces Tables 1–2 from paper)
gcc -O2 -o real_bench ewlr.c ewlr_v6.c real_data_benchmark.c -lm -lpthread
./real_bench

# Lock-free v10 (self-contained)
gcc -O3 -o benchmark_v10 ewlr_v10.c -lm -lpthread
./benchmark_v10
```

### ALEX comparison (requires ALEX cloned alongside)

```bash
# Clone ALEX into the same directory
git clone https://github.com/microsoft/ALEX

gcc -O2 -c ewlr.c -o ewlr.o
gcc -O2 -c ewlr_v6.c -o ewlr_v6.o
g++ -O2 -std=c++17 -fpermissive -march=native \
    -o alex_bench ewlr.o ewlr_v6.o alex_comparison.cpp -I. -I./ALEX/src -lm -lpthread
./alex_bench
```

### Python experiments

```bash
python3 ewlr_theory.py            # Formal proofs
python3 ewlr_benchmarks.py        # vs Skip List, RB, B+ Tree
python3 ewlr_coldstart.py         # Bayesian cold start demo
python3 ewlr_killer.py            # Shifting hotspot workload
python3 ewlr_expensive_restructure.py  # Cost model
```

---

## Algorithm Overview

### Entropy Score (O(k), k=20 constant)

```
E(B) = 10 × (0.7 × E_adj + 0.3 × E_var)
```

- `E_adj`: adjacent inversion rate (gross disorder)  
- `E_var`: normalized spacing variance (interleaved disorder)  
- Weights 0.7/0.3 minimize false negatives at ≤5% false positive rate, validated over 10,000 synthetic buckets

### Heat Decay

```
H_t(B) = H_{t-1}(B) × 0.95^Δt + 1
```

Exponential decay with elapsed time — naturally forgets old hotspots without requiring explicit model retraining.

### Dual-Mode Restructuring

```
restructure(B)  ⟺  E(B) > 7.5          ← hard floor (no bucket stays chaotic)
                 OR  H(B) × E(B) > τ     ← lazy EWLR trigger
```

### Threshold Learning

```
τ_{t+1} = (1 - 0.05) × τ_t + 0.05 × 1.5 × μ_t
```

Converges to within 0.6% of optimal after 100 queries (proof in paper §4.4).

---

## Formal Cost Model

EWLR wins total system cost over RB Tree iff:

```
R > R* = (q × ΔS) / ΔR
```

Measured on S&P 500 (N=200k, 30 runs): **R* = −0.69 μs** — EWLR wins at any positive storage cost.  
Measured vs ALEX (shifting hotspot): **R* = 0.23 μs** — below NVMe SSD (~20 μs), SSD (~100 μs), HDD (~5,000 μs), LAN RTT (~500 μs).

---

## Limitations

- EWLR is 2.35× slower on raw CPU vs BST at tested sizes (N ≤ 200k)
- ALEX achieves lower CPU time on all three tested workloads
- Real-data evaluation uses daily closing prices; tick-by-tick LOB data would strengthen the order-book claim
- Integer keys only (strings and composite keys are future work)
- EMA convergence proof assumes stationary score distribution

---

## Citation

```bibtex
@article{tayade2026ewlr,
  title   = {{EWLR}: Entropy-Weighted Lazy Restructuring for Adaptive Data Organization in Storage-Aware Systems},
  author  = {Tayade, Aniruddha Ravindrakumar},
  journal = {arXiv preprint},
  year    = {2026},
  url     = {https://github.com/AniruddhaTayade/ewlr}
}
```

---

## Hardware Used

AMD Ryzen 5 7535HS · 16 GB RAM · NVIDIA RTX 4050 6GB · Windows 11 Home / WSL2 Ubuntu 24.04 · GCC 13.3.0
