# Limit Order Book & High-Throughput Matching Engine (C++20)

A low-latency **Limit Order Book (LOB)**, **Price-Time Priority (FIFO) Matching Engine**, **Quantitative Strategy Backtester**, and **Nanosecond Latency Benchmark Suite** written from scratch in modern C++20.

Designed to demonstrate systems-engineering progression from a clean STL baseline (`std::map` + `std::list` + `std::unordered_map`) to a zero-allocation, cache-line-aligned architecture (`OrderSlot` object pool + intrusive doubly-linked lists + C++20 `<bit>` occupancy bitmask tick ladder + open-addressed hash table).

---

## Key Features

### 1. Core Matching Engine & Order Book
* **Fixed-Point Integer Pricing:** Prices stored as `uint64_t` integer ticks/paise (`10050` = ₹100.50) to eliminate IEEE-754 floating-point rounding and comparison bugs.
* **Price-Time Priority (FIFO):** Strict price priority (highest bid / lowest ask first) and FIFO time priority at every price level.
* **Order Types & Operations:**
  * **Limit Orders:** Cross the spread if marketable (executing at the **resting maker's price** for price improvement); any unfilled remainder rests passively in the book.
  * **Market Orders:** Sweep liquidity level-by-level; unfilled remainder is discarded and never rests in the book.
  * **Order Cancellation:** $O(1)$ average-time lookup and removal via a secondary order-ID index.
  * **Order Modification (`modify_order`):** Downsizing quantity at the same price **preserves FIFO queue priority**; upsizing or changing price cancels and re-submits at the back of the queue (crossing the spread if applicable).
* **Domain Events (`Trade`):** Decoupled Observer/Listener callback (`set_trade_listener`) emits immutable `Trade` records without polluting the hot matching path.

### 2. Two Architectural Implementations
| Component | Baseline Engine (`OrderBook` / `MatchingEngine`) | Zero-Allocation Engine (`FlatOrderBook` / `FastMatchingEngine`) |
|---|---|---|
| **Price Levels** | `std::map<Price, PriceLevel>` (Red-Black Tree) | Direct-indexed contiguous tick array (`32,768` ticks) + 64-bit occupancy bitmaps (`std::countl_zero` / `std::countr_zero`) |
| **Order Queues** | `std::list<Order>` (heap node per order) | Index-based intrusive doubly-linked list inside pre-allocated 64-byte cache-line `OrderSlot`s (`alignas(64)`) |
| **Order ID Index** | `std::unordered_map<OrderId, OrderLocation>` | Pre-allocated open-addressed linear-probing hash table (SplitMix64 + tombstones) |
| **Memory on Hot Path** | Dynamic `new` / `delete` per node & level | **Zero runtime heap allocations** (`trades_` pre-reserved) |

### 3. Quantitative Simulation & Backtesting Layer
* **Stochastic Market Simulator (`MarketGenerator`):** Deterministic Mersenne Twister (`std::mt19937_64`) random-walk order flow generating Limit orders (60%), Market orders (30%), and Cancellations (10%).
* **Accounting & Risk Engine (`Portfolio`):** Double-entry cash/inventory tracking supporting Long, Short, scaling/averaging in, partial exits, position flips, Realized & Mark-to-Market Unrealized PnL, transaction costs (basis points), Peak Equity, and Maximum Drawdown.
* **SMA Crossover Strategy (`SmaCrossoverStrategy`):** $O(1)$ sliding-window Fast/Slow Simple Moving Average crossover signal generator decoupled via a pending-order event queue to prevent re-entrancy iterator invalidation.

---

## Project Structure

```text
limit-order-book/
├── Makefile
├── README.md
├── include/lob/
│   ├── Types.hpp              # Domain aliases (OrderId, Price, Quantity, Timestamp) & scoped enums
│   ├── Order.hpp              # 40-byte cache-packed Order value object + static_assert checks
│   ├── Trade.hpp              # Immutable Trade execution domain event
│   ├── PriceLevel.hpp         # Level 2 aggregate depth + FIFO order queue
│   ├── OrderBook.hpp          # Baseline STL OrderBook + O(1) cancel + modify + verify_invariants()
│   ├── MatchingEngine.hpp     # Baseline FIFO MatchingEngine + Observer trade listener
│   ├── FlatOrderBook.hpp      # Phase 2 zero-allocation book (64B OrderSlot pool + <bit> tick ladder)
│   ├── FastMatchingEngine.hpp # Phase 2 zero-allocation MatchingEngine
│   ├── Portfolio.hpp          # Position, cost basis, realized/unrealized PnL, fees & drawdown
│   ├── MarketGenerator.hpp    # Reproducible stochastic market order-flow generator
│   └── Strategy.hpp           # O(1) Dual-SMA Crossover quantitative strategy
├── apps/
│   ├── main.cpp               # Visual Level 2 Order Book Depth Ladder demo
│   └── backtest_app.cpp       # 10,000-event Quantitative Backtester & Tear Sheet
├── tests/
│   ├── test_orderbook.cpp     # Empty book, BBO/spread, aggregation, pruning, duplicate IDs
│   ├── test_matching.cpp      # Exact fills, price improvement, FIFO priority, sweeps, market, modify
│   ├── test_portfolio.cpp     # Long/short accounting, scaling, partial exit, flip, drawdown
│   └── test_differential.cpp  # 5,000-op randomized fuzzing vs. NaiveReferenceEngine + invariants
└── benchmarks/
    └── benchmark_engine.cpp   # Steady Poisson & Bursty Micro-Storm latency/throughput suite
```

---

## Design Patterns & Low-Level C++ Techniques Used

* **Cache-Line Packing & Compile-Time Contracts:** `Order` is ordered descending by alignment (`40` bytes, `alignof == 8`) and `OrderSlot` uses `alignas(64)` (`64` bytes — exactly one CPU cache line), enforced at compile time via `static_assert`.
* **Value Object & Domain Event:** `Order` and `Trade` are lightweight standard-layout structs free of I/O or locking.
* **Facade & Observer Pattern:** `MatchingEngine` exposes a simple `submit_order` / `cancel_order` / `modify_order` facade and notifies downstream consumers via `TradeListener`.
* **Design by Contract (`verify_invariants()`):** Verifies after every randomized fuzz step that `best_bid < best_ask` (book is never crossed), every `PriceLevel` volume equals the sum of its resting orders, and the secondary hash index matches total resting orders.
* **Differential Testing (Test Oracle):** Compares the optimized engine trade-for-trade against a slow, obviously-correct brute-force `NaiveReferenceEngine` (`std::vector<Order>`).
* **Event Queue Decoupling:** Strategy signals triggered inside trade callbacks are queued and drained after the active matching loop completes, preventing iterator invalidation.

---

## Build, Test & Sanitizer Commands

Requires `g++` with C++20 support and `make` (tested on GCC 16, `-std=c++20 -O3 -Wall -Wextra -Werror`).

```bash
# Build and run all unit tests & differential fuzzing
make test

# Run individual test suites
make test_orderbook
make test_matching
make test_portfolio
make test_differential

# Build and run with AddressSanitizer + UndefinedBehaviorSanitizer
# (Requires libasan and libubsan installed)
make sanitize

# Run the Level 2 Order Book Depth Ladder demo
make app && ./main_app

# Run the 10,000-event Quantitative Backtester
make backtest

# Run the Poisson & Bursty latency/throughput benchmark suite
make benchmark

# Clean built binaries
make clean
```

---

## Verification Results

### 1. Unit Tests, Differential Fuzzing & Sanitizers
* **`test_orderbook`:** 5/5 passed (empty book, BBO & spread, price level aggregation, cancellation & pruning, duplicate ID rejection).
* **`test_matching`:** Exact fills, Maker price-improvement invariant, FIFO retention on partial fills, multi-level sweeps, market orders, trade listener callbacks, and `modify_order` priority rules.
* **`test_portfolio`:** 5/5 passed (long open + 5 bps fee, scaling/averaging cost basis, partial exit PnL & basis preservation, long-to-short flip, mark-to-market & max drawdown).
* **`test_differential`:** 5,000 randomized Limit/Market/Cancel operations produced **3,968 / 3,968 identical trades** (`MakerId`, `TakerId`, `Price`, `Quantity`) against `NaiveReferenceEngine`, with `verify_invariants()` passing after every single step.
* **ASan & UBSan (`make sanitize`):** Clean across all test suites and the 10,000-event backtest — **0 memory leaks, 0 out-of-bounds accesses, 0 undefined behavior**.

### 2. Quantitative Backtest Sample Output (`make backtest`)
10,000 synthetic market events (`seed = 42`, Fast SMA = 5, Slow SMA = 20, Size = 10 shares, 5 bps fee):
* **Strategy Orders Submitted / Fills:** 824 orders / 1,081 fills (1,081 shares)
* **Starting Capital:** ₹100,000.00 → **Final Equity:** ₹99,051.06 (`-0.95%`)
* **Realized PnL / Fees:** `-₹541.29` / `₹406.60`
* **Maximum Drawdown:** `₹949.99` (`0.95%`)
* *(Demonstrates how transaction cost friction impacts trend-following returns on a random walk; simulated backtest results do not imply future returns.)*

### 3. Head-to-Head Benchmark Results (`make benchmark`)
Single-threaded, 10,000-op cache warmup, `std::chrono::steady_clock` per-operation timing with `do_not_optimize` compiler barriers, compiled with `-std=c++20 -O3`:

**Regime 1 — Steady Poisson Order Flow (200,000 ops)**
*Baseline STL: `3,136,081 ops/sec` | Phase 2 Flat Pool: `3,117,635 ops/sec`*

| Engine | Operation | Count | Throughput (op/s) | p50 (ns) | p90 (ns) | p99 (ns) | p99.9 (ns) | Max (ns) |
|---|---|---:|---:|---:|---:|---:|---:|---:|
| **STL Baseline** | Add Limit Order | 110,007 | 4,503,798 | 141 | 270 | 1,123 | 4,950 | 1,329,330 |
| **Phase 2 Flat** | Add Limit Order | 110,007 | **5,040,114** | 160 | **231** | 1,232 | 5,120 | **49,846** |
| **STL Baseline** | Cancel Order | 50,183 | **11,071,788** | **60** | **150** | **461** | 1,693 | **14,638** |
| **Phase 2 Flat** | Cancel Order | 50,183 | 6,077,013 | 150 | 210 | 582 | **1,593** | 48,443 |
| **STL Baseline** | Modify Order | 19,999 | **9,477,449** | **60** | **160** | **641** | 2,564 | **12,314** |
| **Phase 2 Flat** | Modify Order | 19,999 | 5,840,079 | 150 | 221 | 702 | **2,154** | 39,937 |
| **STL Baseline** | Market Match | 19,811 | 2,677,846 | 130 | 320 | 3,327 | **7,705** | 2,864,835 |
| **Phase 2 Flat** | Market Match | 19,811 | **4,942,487** | **100** | **221** | **3,206** | 9,388 | **53,342** |

**Regime 2 — Bursty Micro-Storm Flow (200,000 ops)**
*Baseline STL: `3,338,386 ops/sec` | Phase 2 Flat Pool: `2,887,022 ops/sec`*

| Engine | Operation | Count | Throughput (op/s) | p50 (ns) | p90 (ns) | p99 (ns) | p99.9 (ns) | Max (ns) |
|---|---|---:|---:|---:|---:|---:|---:|---:|
| **STL Baseline** | Add Limit Order | 100,269 | 4,457,857 | **140** | **251** | **671** | 5,079 | 2,481,082 |
| **Phase 2 Flat** | Add Limit Order | 100,269 | **4,772,719** | 170 | 271 | 762 | **4,929** | **77,829** |
| **STL Baseline** | Cancel Order | 49,658 | **15,611,226** | **50** | **81** | **261** | **1,122** | **13,065** |
| **Phase 2 Flat** | Cancel Order | 49,658 | 5,758,102 | 160 | 251 | 521 | 1,322 | 22,092 |
| **STL Baseline** | Modify Order | 20,120 | **14,087,998** | **50** | **90** | **441** | 1,463 | **37,432** |
| **Phase 2 Flat** | Modify Order | 20,120 | 5,715,753 | 160 | 260 | 551 | **1,272** | 52,040 |
| **STL Baseline** | Market Match | 29,953 | 3,393,151 | 121 | 330 | **3,497** | 9,969 | 1,517,791 |
| **Phase 2 Flat** | Market Match | 29,953 | **4,355,875** | **110** | **241** | 4,018 | **6,322** | **171,447** |

#### Architectural Tradeoffs Observed
1. **Worst-Case `Max` Spike Elimination (27×–53× Improvement):** Pre-allocating the 64-byte `OrderSlot` pool and reserving `trades_` completely eliminated multi-millisecond `std::vector` reallocation and allocator stalls—cutting `Add Limit` max spikes from **1.33–2.48 ms** down to **49.8–77.8 µs**, and `Market Match` max spikes from **1.52–2.86 ms** down to **53.3–171.4 µs**.
2. **Faster Matching Path (1.85× Steady Market Match Throughput):** Direct tick indexing and `<bit>` occupancy bitmaps boosted steady `Market Match` throughput from **2.68M → 4.94M ops/sec** (`p50`: **130 ns → 100 ns**).
3. **Cache Working-Set Tradeoff on `Cancel` / `Modify`:** `FlatOrderBook`'s `HASH_CAPACITY` (`1 << 20` entries = 16 MB) plus 262K `OrderSlot`s (16 MB) exceeds L2 cache, so random SplitMix64 probes in `cancel_order` / `modify_order` incur L3/RAM latency (~150 ns `p50`), whereas `std::unordered_map` kept only active orders (~2K–10K entries) warm inside L1/L2 cache (~50–60 ns `p50`). Sizing the flat hash table to the active working set (or using direct slot-ID indexing when IDs are sequential) closes this gap.
