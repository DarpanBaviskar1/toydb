# toyDB — A Two-Layer Educational DBMS

[![Build](https://img.shields.io/badge/build-passing-brightgreen)]() [![Language](https://img.shields.io/badge/C-C99-blue)]() [![License](https://img.shields.io/badge/license-MIT-green)]()

> **Course Project** — Database Management System  
> Implements a complete two-layer storage engine: **PF Layer** (paged file + buffer pool + WAL) and **AM Layer** (B+ tree with bulk load, prefix compression, and covering indexes).

---

## Table of Contents

- [Architecture Overview](#architecture-overview)
- [Features](#features)
- [Directory Structure](#directory-structure)
- [Quick Start](#quick-start)
- [Build & Test](#build--test)
- [Benchmarking](#benchmarking)
- [Key Results](#key-results)
- [API Reference](#api-reference)
- [Design Decisions](#design-decisions)
- [Known Limitations](#known-limitations)
- [License](#license)

---

## Architecture Overview

```
┌─────────────────────────────────────────────────────────────┐
│                      AM Layer (amlayer/)                    │
│  ┌─────────────┐  ┌──────────────┐  ┌───────────────────┐  │
│  │ B+ Tree     │  │ Bulk Load    │  │ Prefix Compression│  │
│  │ Indexing    │  │ (Bottom-Up)  │  │ Covering Indexes  │  │
│  └──────┬──────┘  └──────┬───────┘  └────────┬──────────┘  │
│         │                │                   │             │
│         └────────────────┼───────────────────┘             │
│                          ▼                                  │
│              ┌───────────────────────┐                      │
│              │  Record Layer         │                      │
│              │  (Slotted Pages)      │                      │
│              └───────────┬───────────┘                      │
└──────────────────────────┼──────────────────────────────────┘
                           ▼
┌─────────────────────────────────────────────────────────────┐
│                      PF Layer (pflayer/)                    │
│  ┌─────────────┐  ┌──────────────┐  ┌───────────────────┐  │
│  │ Buffer Pool │  │ Write-Ahead  │  │ MVCC              │  │
│  │ (LRU/MRU/   │  │ Logging      │  │ (Version Chains,  │  │
│  │  CLOCK)     │  │ (CRC32,      │  │  GC, Snapshots)  │  │
│  │  + Stats    │  │  ARIES)      │  │                   │  │
│  └─────────────┘  └──────────────┘  └───────────────────┘  │
└─────────────────────────────────────────────────────────────┘
```

- **PF Layer**: Manages 4 KB pages on disk, a configurable buffer pool with three replacement policies, full WAL with CRC32 checksums, ARIES-style recovery, and MVCC.
- **AM Layer**: Implements B+ tree indexes on top of PF pages using slotted-page record layout. Supports fill factor, prefix compression, covering indexes, and bottom-up bulk loading.
- **Record Layer** (`slotted.c/h`): Variable-length records with slot directory, compaction, splitting, and in-place updates.

---

## Features

### Phase 1 — Buffer Pool & Statistics
| Feature | Details |
|---------|---------|
| **Configurable pool size** | `PF_Init(max_bufs)` — 8 to 256+ frames |
| **Replacement policies** | LRU, MRU, CLOCK (second-chance) |
| **I/O statistics** | Logical/physical reads & writes, buffer hits/misses, hit ratio |
| **Resettable counters** | `PF_ResetStats()` for benchmark isolation |

### Phase 2 — Slotted Page Enhancements
| Feature | Details |
|---------|---------|
| **Compaction** | `compact_page()` reclaims space after deletes |
| **Page split** | `split_page()` handles overflow, balances records |
| **In-place updates** | Same/smaller/larger record sizes |
| **Tombstone deletes** | Logical deletion with space reclamation |

### Phase 3 — B+ Tree Enhancements
| Feature | Details |
|---------|---------|
| **Fill factor** | 50–90% via `AM_CreateIndexWithOptions()` |
| **Prefix compression** | Internal nodes store common prefix once (`prefixLength`) |
| **Covering indexes** | Non-key columns in leaf (`includeLength`) |
| **Bulk loading** | `AM_BulkLoadIndex()` — bottom-up from pre-sorted data |
| **Path tracking** | Stack-based (`amstack.c`) for split propagation |

### Phase 4 — WAL + MVCC + Checksums
| Feature | Details |
|---------|---------|
| **LSN-based WAL** | Sequential log records with prev/undo pointers |
| **CRC32 checksums** | Packed on-disk header (`__attribute__((packed))`) |
| **Transactions** | `WAL_Begin/Commit/AbortTransaction()` with force flush |
| **Checkpointing** | `WAL_Checkpoint()` + periodic auto-flush |
| **ARIES recovery** | Redo (all) + undo (uncommitted) passes |
| **MVCC** | Version chains per (page, slot), timestamp visibility, GC |

### Phase 5 — Benchmarking & Visualization
| Feature | Details |
|---------|---------|
| **7 workload sections** | Scaling, buffer pool, fill factor, TPCC, Social, Logging, WAL |
| **4 database sizes** | 1K, 10K, 100K, 1M keys |
| **3 buffer policies × sizes** | LRU/MRU/CLOCK × 8/16/32/64/128/256 frames |
| **3 fill factors** | 50%, 70%, 90% |
| **3 OLTP workloads** | TPCC (mixed), Social (write-heavy/recent), Logging (append-only) |
| **Outputs** | CSV, JSON, self-contained HTML dashboard (Chart.js, no CDN) |
| **CLI** | `--quick`, `--sizes`, `--pool`, `--fill`, `--ops`, `--seed`, `--out`, `--keep` |

---

## Directory Structure

```
toydb/
├── README.md                    # This file
├── slotted.c / slotted.h        # Record layer (slotted pages)
├── pflayer/                     # Page File Layer
│   ├── Makefile
│   ├── buf.c / buf.h            # Buffer pool (LRU/MRU/CLOCK + stats)
│   ├── hash.c / hash.c          # Hash table for page lookup
│   ├── pf.c / pf.h              # Public PF API
│   ├── pftypes.h                # Internal PF types
│   ├── wal.c / wal.h            # WAL + MVCC + CRC32
│   └── test_*.c                 # PF layer unit tests
├── amlayer/                     # Access Method Layer
│   ├── makefile
│   ├── am.h                     # Public AM API
│   ├── am.c                     # B+ tree splits, prefix compression
│   ├── amfns.c                  # Create/destroy, insert, delete, bulk load
│   ├── amsearch.c               # Search with prefix decompression
│   ├── aminsert.c               # Insert logic
│   ├── amscan.c                 # Index scans
│   ├── amstack.c                # Path stack for splits
│   ├── amglobals.c              # Global state
│   ├── amprint.c                # Debug printing
│   ├── analysis.c               # Phase 1-3 micro-benchmarks
│   ├── benchmark.c              # Phase 5 full benchmark harness
│   ├── dashboard_template.html  # Chart.js dashboard template
│   ├── generate_submission.py   # CSV → submission.md + charts
│   ├── submission.md            # Generated report
│   ├── test1.c / test2.c / test3.c  # Original assignment tests
│   ├── misc.c                   # Test helpers
│   └── testam.h                 # Test constants
└── results/                     # Generated by benchmark_runner (git-ignored)
    ├── benchmark_results.csv
    ├── benchmark_results.json
    └── dashboard.html
```

---

## Quick Start

```bash
# 1. Clone / enter project
cd toydb

# 2. Build both layers
cd pflayer && make
cd ../amlayer && make amlayer.o

# 3. Run Phase 1-3 analysis (micro-benchmarks)
make analysis_runner && ./analysis_runner

# 4. Run Phase 5 benchmark (full sweep ~8s)
make benchmark-full
# or: ./benchmark_runner --quick --out ../results_quick  # ~2s

# 5. Open interactive dashboard
open ../results/dashboard.html     # macOS
xdg-open ../results/dashboard.html # Linux
```

---

## Build & Test

### PF Layer
```bash
cd pflayer
make              # builds pflayer.o (buf.o, hash.o, pf.o, wal.o)
make testpf       # builds testpf (requires testpf.c)
make testhash     # builds testhash
```

### AM Layer
```bash
cd amlayer
make amlayer.o                    # builds combined amlayer.o
make analysis_runner              # builds analysis_runner
make benchmark_runner             # builds benchmark_runner
make analysis-run                 # runs analysis_runner
make benchmark-run                # runs ./benchmark_runner --quick
make benchmark-full               # runs ./benchmark_runner (full)
```

### Clean Rebuild
```bash
cd pflayer && rm -f *.o pflayer.o wal.log
cd ../amlayer && rm -f *.o analysis_runner benchmark_runner a.out amlayer.o
# Then rebuild
```

---

## Benchmarking

### Full Sweep (83 metrics, ~8 seconds)
```bash
cd amlayer
./benchmark_runner
```
Outputs to `../results/`:
- `benchmark_results.csv` — 83 rows, machine-readable
- `benchmark_results.json` — structured, same data
- `dashboard.html` — self-contained Chart.js UI (no network)

### Quick Mode (~2 seconds)
```bash
./benchmark_runner --quick --out ../results_quick
```

### Custom Runs
```bash
# Specific sizes
./benchmark_runner --sizes 10000,100000 --pool 32,64 --fill 50,70

# Stress test with more operations
./benchmark_runner --ops 50000 --workload-records 200000

# Deterministic seed for reproducibility
./benchmark_runner --seed 12345

# Keep temporary database files for inspection
./benchmark_runner --keep
```

### CLI Reference
| Option | Default | Description |
|--------|---------|-------------|
| `--quick` | off | Reduced sizes (1K/10K), fewer ops |
| `--sizes` | `1000,10000,100000,1000000` | Comma-separated key counts |
| `--pool` | `8,16,32,64,128,256` | Buffer pool frame counts |
| `--fill` | `50,70,90` | Fill factor percentages |
| `--ops` | `20000` | Operations per workload |
| `--workload-records` | `100000` | Keys for TPCC/Social/Logging |
| `--out` | `../results` | Output directory |
| `--template` | `dashboard_template.html` | Dashboard HTML template |
| `--seed` | `42` | RNG seed (deterministic) |
| `--keep` | off | Don't delete temp files |
| `--help` | — | Show help |

### Environment Variables
```bash
export TOYDB_RESULTS_DIR=/custom/results/path
export TOYDB_DASHBOARD_TEMPLATE=/path/to/template.html
export TOYDB_DEBUG=1          # verbose debug output
```

---

## Key Results

> **Full benchmark sweep: 83 metrics, 0 failed operations, exit code 0**

| Metric | Value |
|--------|-------|
| **Bulk load @ 1M keys** | 9.46 M rec/s, 3,956 pages, 16.2 B/rec |
| **Sorted incremental @ 1M** | 2.42 M rec/s, 7,936 pages, 32.5 B/rec |
| **Random incremental @ 1M** | 0.26 M rec/s, 5,738 pages, 23.5 B/rec |
| **Point read (2→3 level)** | 5.0 → 7.0 page accesses |
| **LRU vs MRU (64 frames, skewed)** | 97.6% / 34.5% hits; 0.17 / 4.59 phys I/O/op |
| **Fill factor 50→70→90** | 794 → 595 → 594 pages (free space caps at ~70%) |
| **WAL off→on (2000 inserts)** | 1.94 M → 13.3 K inserts/s; 8.4 MB log, 2,021 records |

*Page counts, bytes/record, and accesses/op are deterministic (fixed seed); throughput varies ±5%.*

### Generated Report
```bash
cd amlayer && python3 generate_submission.py
```
Creates:
- `submission.md` — formatted tables for submission
- `charts/*.png` — metric visualizations

---

## API Reference

### PF Layer (`pflayer/pf.h`)
```c
void PF_Init(int max_bufs);              // Initialize buffer pool
int PF_OpenFile(char *fname, int policy); // Open file with policy
int PF_CloseFile(int fd);
int PF_GetThisPage(int fd, int pagenum, char **buf);
int PF_AllocPage(int fd, int *pagenum, char **buf);
int PF_UnfixPage(int fd, int pagenum, int dirty);
void PF_GetStats(PFStats *stats);
void PF_ResetStats(void);
int PF_WAL_Init(char *log_file);
int PF_WAL_Checkpoint(void);
int PF_WAL_Shutdown(void);
```

**Policies**: `PF_LRU (0)`, `PF_MRU (1)`, `PF_CLOCK (2)`

### AM Layer (`amlayer/am.h`)
```c
int AM_CreateIndex(char *file, int idx, char attr_type, int attr_len);
int AM_CreateIndexWithOptions(char *file, int idx, char attr_type, int attr_len,
                              float fill_factor, int prefix_compress, int covering, int include_len);
int AM_DestroyIndex(char *file, int idx);
int AM_OpenIndexScan(int fd, char attr_type, int attr_len, int op, char *val);
int AM_FindNextEntry(int sd);
int AM_CloseIndexScan(int sd);
int AM_InsertEntry(int fd, char attr_type, int attr_len, char *val, RecIdType rec_id);
int AM_DeleteEntry(int fd, char attr_type, int attr_len, char *val, RecIdType rec_id);
int AM_BulkLoadIndex(int fd, char *sorted_file);  // fd opened with PF_LRU
```

**Attribute types**: `INT_TYPE`, `CHAR_TYPE`, `FLOAT_TYPE`  
**Scan ops**: `EQ_OP`, `NE_OP`, `LT_OP`, `GT_OP`, `LE_OP`, `GE_OP`

### WAL (`pflayer/wal.h`)
```c
int WAL_Init(WAL_Config *cfg);
int WAL_Shutdown(void);
int WAL_WriteLogRecord(int type, int txn, int page, char *data, int len,
                       LSN prev, LSN undo, LSN *out);
int WAL_ForceFlush(LSN lsn);
int WAL_Checkpoint(void);
int WAL_Recovery(int (*redo)(WAL_LogRecord*), int (*undo)(WAL_LogRecord*));
int WAL_BeginTransaction(int txn_id);
int WAL_CommitTransaction(int txn_id);
int WAL_AbortTransaction(int txn_id);
```

### MVCC (`pflayer/wal.h`)
```c
int MVCC_CreateVersion(int page, int slot, int txn, char *data, int len);
MVCC_Version *MVCC_GetVisibleVersion(int page, int slot, int txn, int ts);
int MVCC_GarbageCollect(int oldest_active_ts);
```

---

## Design Decisions

| Area | Decision | Rationale |
|------|----------|-----------|
| **Page size** | 4096 bytes | Standard OS page size, fits in single I/O |
| **Buffer pool** | Frame table + hash + doubly-linked lists | O(1) lookup, O(1) LRU/MRU/CLOCK |
| **CLOCK policy** | Second-chance with reference bit | Better than FIFO, simpler than true LRU |
| **Slotted pages** | Slot dir forward, records backward | Fast inserts, easy compaction, variable lengths |
| **B+ tree order** | ~254 keys/leaf (int, fill=50%) | Maximizes fanout for 4 KB pages |
| **Prefix compression** | Common prefix in internal header | Reduces internal node size 30–50% |
| **Bulk load** | Bottom-up, pack leaves at fill factor | 750× fewer page accesses vs incremental |
| **WAL format** | Packed header (`__attribute__((packed))`) | Eliminates CRC32 mismatch from struct padding |
| **LSN** | `(file_id, offset)` | Supports log rotation, 64-bit offset |
| **MVCC** | Per-(page,slot) version chain | Fine-grained, no tuple headers in records |
| **Recovery** | ARIES redo (all) + undo (uncommitted) | Industry standard, proven correctness |

---

## Known Limitations

1. **No leaf merge on delete** — `AM_DeleteEntry` marks tombstones but never merges/redistributes underfull leaves. Page count doesn't shrink after bulk deletes.
2. **Prefix compression & covering indexes always ON** — Benchmarks don't measure on/off impact.
3. **Scan cursors not crash-recoverable** — Cursor = (page, slot) with page unfix'ed between `AM_FindNextEntry` calls.
4. **Single-threaded** — No latch coupling or lock manager; not concurrent-safe.
5. **No log rotation** — WAL file grows to `max_log_size` (default 100 MB) then errors.
6. **Results directory not tracked** — Delete `results/` and re-run rather than editing outputs.

---



## License

MIT License — free for educational and research use.

---

## Acknowledgments

- Based on the **Minibase / SimpleDB** pedagogical framework
- WAL design follows **ARIES** (Mohan et al., 1992)
- B+ tree bulk loading follows **standard bottom-up construction**
- CRC32 implementation uses **slicing-by-8** table-driven algorithm

---
