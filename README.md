# xv6-riscv-lecar: Reinforcement Learning-Driven Buffer Cache Replacement

[![Operating System](https://img.shields.io/badge/OS-xv6--riscv-blue.svg)](https://github.com/mit-pdos/xv6-riscv)
[![Paper](https://img.shields.io/badge/USENIX_HotStorage'18-LeCaR-green.svg)](https://files.usenix.org/s3fs-public/cdn/hotstorage18-paper-vietri.pdf)
[![Algorithm](https://img.shields.io/badge/ML-Online_Regret_Minimization-orange.svg)]()
[![License](https://img.shields.io/badge/License-MIT-lightgrey.svg)](LICENSE)

An implementation of the **LeCaR** (*Learning Cache Replacement*) online reinforcement learning engine and our novel **LeCaR-A** (*Selective Stale Block Decay*) algorithm inside the **xv6-riscv** operating system kernel.

* **Author:** Rajnish (`B24DS024`)

---

## 1. The Problem in xv6 Buffer Cache

The standard MIT xv6-riscv operating system maintains a fixed pool of `NBUF = 30` in-memory block buffers (`kernel/bio.c`) managed strictly by **Least Recently Used (LRU)** eviction. 

Operating system buffer caches face two classic pathologies under static heuristics:
1. **LRU Scan Pollution:** A sequential read of a large file (e.g., > 30 blocks) flushes hot metadata, directory blocks, and inodes out of memory, causing subsequent system calls to stall on disk I/O.
2. **LFU Frequency Stagnation:** Pure Least Frequently Used (LFU) resists scan pollution, but when an application shifts its working set, obsolete blocks with high historical frequency hoard cache slots indefinitely, starving active data.

---

## 2. What We Are Doing: In-Kernel LeCaR

We integrated **LeCaR** (*Vietri et al., USENIX HotStorage '18*) directly into `kernel/bio.c`:
* Models cache replacement as an **Online Multi-Armed Bandit / Regret Minimization** problem.
* Maintains two policy experts: $E_{LRU}$ and $E_{LFU}$.
* Uses dynamic weights ($W_{LRU} + W_{LFU} = 1000$) updated via exponential gradient descent.
* Employs two bounded FIFO shadow history queues ($H_{LRU}$ and $H_{LFU}$) to detect suboptimal evictions (regret events) and penalize the underperforming policy on cache misses.
* Operates strictly in **bare-metal C** using fixed-point integer math ($O(1)$ decision overhead, no floating-point operations).

---

## 3. How We Improve It: Novel LeCaR-A (Selective Stale Decay)

Under working-set phase shifts, vanilla LFU suffers a severe collapse (hit rate drops to **78.1% with 1,252 misses**). 

To solve this, we introduced **LeCaR-A (Adaptive Aging)**:
* Every epoch of `48` cache misses, the kernel scans buffers and applies an exponential half-life bitshift decay ($\text{freq} \leftarrow \max(1, \text{freq} \gg 1)$) exclusively to blocks that have been inactive for `> 40` ticks.
* Active blocks preserve their frequency, while abandoned blocks quickly lose priority.
* **Result:** LeCaR and LeCaR-A cut cache misses by **~50% (down to 627 / 642 misses)** during working-set phase shifts.

---

## 4. Repository Structure

```text
xv6-riscv-lecar/
├── kernel/
│   ├── cache_stat.h      # Telemetry structure & 4-way policy flags (LRU, LFU, LECAR, LECAR_A)
│   ├── buf.h             # Extended buffer structure (access_time and freq fields)
│   ├── bio.c             # In-kernel LeCaR engine, shadow history queues, regret & aging logic
│   ├── defs.h            # Function prototypes for LeCaR and system calls
│   ├── syscall.h         # System call numbers (SYS_cache_policy: 23, SYS_cache_stats: 24)
│   ├── syscall.c         # Syscall dispatch table
│   └── sysfile.c         # Syscall argument handlers
│
├── user/
│   ├── user.h            # User prototypes for cache_policy() and cache_stats()
│   ├── usys.pl           # RISC-V assembly ecall stubs
│   ├── cache_eval.c      # Fair multi-workload benchmark (Zipfian 80/20, Build, Phase Shift)
│   └── cache_bench.c     # Phase-shift stress test (demonstrates LFU collapse vs. LeCaR)
│
├── eval/
│   ├── generate_plots.py # Python script generating evaluation charts
│   └── plots/            # High-resolution evaluation charts (.png)
│       ├── hit_rate_comparison.png
│       ├── miss_comparison.png
│       ├── lecar_weight_evolution.png
│       ├── phase_shift_breakdown.png
│       └── regret_telemetry.png
│
├── docs/
│   ├── REPORT.md         # Detailed markdown report
│   ├── REPORT.pdf        # Compiled publication-grade PDF report
│   └── REPORT.tex        # LaTeX source for the final report
│
├── Makefile              # Build configuration with user benchmarks included
└── README.md             # This reproduction and project guide
```

---

## 5. Step-by-Step Reproduction Guide

To build and reproduce all experimental results, clone the official MIT xv6 repository and overlay this repository on top of it.

### Step 1: Clone Official MIT xv6-riscv
```bash
git clone https://github.com/mit-pdos/xv6-riscv.git
cd xv6-riscv
```

### Step 2: Overlay This Repository
Clone this repository and copy all files directly into the `xv6-riscv` directory to overwrite the baseline files:
```bash
# Clone this repo into a sibling folder
git clone https://github.com/rajnish326/xv6-riscv-lecar.git ../xv6-riscv-lecar

# Copy and overwrite files into xv6-riscv
cp -r ../xv6-riscv-lecar/* .
```

### Step 3: Compile and Boot in QEMU
```bash
make clean
make qemu
```

### Step 4: Run Benchmarks Inside xv6

Once the xv6 shell (`$ `) appears:

#### A. Fair & Realistic Multi-Workload Suite (Zipfian, Build, Shift)
```bash
$ cache_eval
```
*Evaluates LRU, LFU, Vanilla LeCaR, and LeCaR-A across 12 files (42 blocks) over 6,471 references.*

#### B. Working-Set Shift Stress Test (LFU Collapse vs. LeCaR Recovery)
```bash
$ cache_bench
```
*Demonstrates pure LFU collapsing to 78.1% hit rate (1,252 misses) and LeCaR cutting misses in half (627 misses).*

To exit QEMU: press `Ctrl-A` then `X`.

---

## 6. Key Empirical Results Summary

### Fair Multi-Workload Suite (`cache_eval`, 6,471 Lookups across 42 Blocks on 30 Buffers)
| Workload | Pure LRU | Pure LFU | Vanilla LeCaR | LeCaR-A (Novel) | Best Policy |
| :--- | :---: | :---: | :---: | :---: | :--- |
| **Zipfian (80/20 Skew)** | 98.7% (34 misses) | **99.3% (19 misses)** | 99.0% (27 misses) | **99.2% (22 misses)** | LFU / LeCaR-A |
| **Build Pipeline** | 99.7% (11 misses) | **99.8% (7 misses)** | **99.8% (7 misses)** | **99.8% (7 misses)** | All frequency-aware |
| **Phase Shift (with noise)**| **97.7% (67 misses)** | 97.0% (86 misses) | 97.5% (73 misses) | 97.4% (75 misses) | Pure LRU |
| **Overall Combined** | **99.0% (60 misses)** | **99.0% (64 misses)** | 98.9% (65 misses) | 98.9% (67 misses) | Robust Parity (±0.1%) |

### Working-Set Shift Stress Test (`cache_bench`)
* **Pure LFU:** Collapses to **78.1%** hit rate (**1,252 misses**).
* **Vanilla LeCaR:** Adapts autonomously to **89.0%** hit rate (**627 misses** → **50% miss reduction**).
* **LeCaR-A:** Eliminates stale block frequency hoarding, achieving **88.8%** hit rate (**642 misses**).

### Evaluation Charts

![Hit Rate Comparison](eval/plots/hit_rate_comparison.png)

![Phase Shift Breakdown](eval/plots/phase_shift_breakdown.png)

![LeCaR Weight Evolution](eval/plots/lecar_weight_evolution.png)

---

## 7. References
1. **LeCaR Paper:** G. Vietri et al., *"Driving Cache Replacement with Reinforcement Learning"*, USENIX HotStorage '18. [PDF](https://files.usenix.org/s3fs-public/cdn/hotstorage18-paper-vietri.pdf)
2. **Original SyLab Simulator:** [https://github.com/sylab/LeCaR](https://github.com/sylab/LeCaR)
3. **MIT xv6-riscv:** R. Cox, F. Kaashoek, R. Morris. [xv6 Repository](https://github.com/mit-pdos/xv6-riscv)
4. **ARC:** N. Megiddo and D. S. Modha, *"ARC: A Self-Tuning, Low Overhead Replacement Cache"*, USENIX FAST '03.
