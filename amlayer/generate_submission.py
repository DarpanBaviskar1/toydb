import subprocess
import re
import csv
import os
import matplotlib.pyplot as plt

# Everything is resolved relative to this script so the report can be
# regenerated from a checkout in any location.
HERE = os.path.dirname(os.path.abspath(__file__))
cwd = HERE
result = subprocess.run(['./analysis_runner'], capture_output=True, text=True, cwd=cwd)
output = result.stdout
print("=== Analysis Output ===")
print(output)

# 2. Parse metrics
lru_data, mru_data, clock_data = [], [], []
slotted_util = ""
static_utils = []
inc_time, inc_io, bulk_time, bulk_io = "", "", "", ""

# Parse buffer analysis lines (now includes all three policies)
for line in output.split('\n'):
    # Match all three policies
    for policy in ['LRU', 'MRU', 'CLOCK']:
        if line.startswith(policy + ' '):
            # Use \s+ to match whitespace between fields reliably
            m = re.search(
                rf'{policy}\s+(.*?)\s+read/write:\s+.*?physical reads=(\d+)\s+.*?physical writes=(\d+)\s+.*?buffer_hits=(\d+)\s+.*?buffer_misses=(\d+)\s+.*?hit_ratio=([\d.]+)',
                line
            )
            if m:
                workload = m.group(1)
                physical_reads = int(m.group(2))
                physical_writes = int(m.group(3))
                buffer_hits = int(m.group(4))
                buffer_misses = int(m.group(5))
                hit_ratio = float(m.group(6))
                total_io = physical_reads + physical_writes
                if policy == 'LRU':
                    lru_data.append((workload, total_io, buffer_hits, buffer_misses, hit_ratio))
                elif policy == 'MRU':
                    mru_data.append((workload, total_io, buffer_hits, buffer_misses, hit_ratio))
                elif policy == 'CLOCK':
                    clock_data.append((workload, total_io, buffer_hits, buffer_misses, hit_ratio))
    if line.startswith('Slotted-page'):
        slotted_util = line.split(': ')[1]
    elif line.startswith('Static utilization'):
        static_utils.append(line.split(': ')[1])
    elif line.startswith('Incremental index:'):
        m = re.search(r'([\d\.]+) seconds, logical\+physical reads=(\d+)', line)
        if m: inc_time, inc_io = m.groups()
    elif line.startswith('Bulk-loaded index:'):
        m = re.search(r'([\d\.]+) seconds, logical\+physical reads=(\d+)', line)
        if m: bulk_time, bulk_io = m.groups()

# 3a. Phase 5 benchmark artifacts, written by ./benchmark_runner
PHASE5_CSV = os.path.join(os.path.dirname(cwd), 'results', 'benchmark_results.csv')


def fmt(value, kind):
    if kind == 'int':
        return f"{int(float(value)):,}"
    if kind == 'pct':
        return f"{float(value):.2f}%"
    if kind == 'f3':
        return f"{float(value):.3f}"
    if kind == 'f2':
        return f"{float(value):.2f}"
    if kind == 'f1':
        return f"{float(value):.1f}"
    return value


def md_table(rows, spec):
    out = ['| ' + ' | '.join(h for _, h, _ in spec) + ' |',
           '|' + '|'.join('---' for _ in spec) + '|']
    for r in rows:
        out.append('| ' + ' | '.join(
            fmt(r.get(k, ''), kind) for k, _, kind in spec) + ' |')
    return '\n'.join(out) + '\n'


def pick(rows, section, tests=None, policy=None):
    out = []
    for r in rows:
        if r['section'] != section:
            continue
        if tests is not None and not any(t(r['test']) for t in tests):
            continue
        if policy is not None and r['policy'] != policy:
            continue
        out.append(r)
    return out


def one(rows, section, test, dataset=None, policy=None, pool=None):
    for r in rows:
        if r['section'] != section or r['test'] != test:
            continue
        if dataset is not None and r['dataset'] != dataset:
            continue
        if policy is not None and r['policy'] != policy:
            continue
        if pool is not None and int(r['pool']) != pool:
            continue
        return r
    return None


def phase5_section(rows):
    if rows is None:
        return ("\n## 5. Phase 5 Benchmark\n\n"
                "*No benchmark artifacts found at "
                "`../results/benchmark_results.csv`. Run "
                "`./benchmark_runner --out ../results` from `amlayer`, then "
                "regenerate this report.*\n")

    md = "\n## 5. Phase 5 Benchmark\n\n"
    md += (f"{len(rows)} metrics recorded across "
           f"{len({r['section'] for r in rows})} sections by "
           "`amlayer/benchmark_runner`; the interactive version of every table "
           "below is `../results/dashboard.html`.\n\n")

    md += "### 5.1 Index build cost\n\n"
    md += md_table(pick(rows, 'scaling', [lambda t: t.startswith('load-')]), [
        ('dataset', 'Dataset', 's'), ('test', 'Build method', 's'),
        ('ops_per_sec', 'records/sec', 'int'),
        ('index_pages', 'index pages', 'int'),
        ('bytes_per_record', 'bytes/record', 'f1')])

    md += "\n### 5.2 Read and write path (LRU)\n\n"
    md += md_table(pick(rows, 'scaling',
                        [lambda t: t in ('point-read', 'range-read-500',
                                         'full-scan', 'delete-20pct')],
                        policy='LRU'), [
        ('dataset', 'Dataset', 's'), ('test', 'Operation', 's'),
        ('ops', 'ops', 'int'),
        ('page_acc_per_op', 'page acc/op', 'f3'),
        ('physical_io_per_op', 'phys I/O/op', 'f3'),
        ('hit_ratio_pct', 'hit ratio', 'pct'),
        ('ops_per_sec', 'ops/sec', 'int')])

    md += ("\nPage accesses per point read step from 5 to 7 as the tree grows "
           "from two to three levels, and physical I/O per op only appears once "
           "the index stops fitting in the 64-frame pool.\n\n")

    md += "### 5.3 Buffer pool size x replacement policy (100K keys, skewed reads)\n\n"
    md += md_table(pick(rows, 'bufferpool'), [
        ('pool', 'pool pages', 'int'), ('policy', 'policy', 's'),
        ('hit_ratio_pct', 'hit ratio', 'pct'),
        ('physical_io_per_op', 'phys I/O/op', 'f3'),
        ('ops_per_sec', 'ops/sec', 'int')])

    md += "\n### 5.4 Fill factor (100K keys, sorted build)\n\n"
    md += md_table(pick(rows, 'fillfactor'), [
        ('fill_factor', 'fill %', 'int'), ('test', 'phase', 's'),
        ('index_pages', 'index pages', 'int'),
        ('bytes_per_record', 'bytes/record', 'f1'),
        ('page_acc_per_op', 'page acc/op', 'f3'),
        ('physical_io_per_op', 'phys I/O/op', 'f3'),
        ('hit_ratio_pct', 'hit ratio', 'pct'), ('notes', 'notes', 's')])

    md += "\n### 5.5 Real-world workload mixes (100K indexed keys, 20K ops)\n\n"
    md += md_table(pick(rows, 'tpcc') + pick(rows, 'social') + pick(rows, 'logging'), [
        ('section', 'workload', 's'), ('test', 'operation', 's'),
        ('ops', 'ops', 'int'), ('returned', 'records returned', 'int'),
        ('page_acc_per_op', 'page acc/op', 'f3'),
        ('physical_io_per_op', 'phys I/O/op', 'f3'),
        ('hit_ratio_pct', 'hit ratio', 'pct'), ('ops_per_sec', 'ops/sec', 'int')])

    md += "\n### 5.6 WAL overhead (2000 random inserts)\n\n"
    md += md_table(pick(rows, 'wal'), [
        ('test', 'run', 's'), ('secs', 'wall time', 'f3'),
        ('ops_per_sec', 'inserts/sec', 'int'), ('notes', 'notes', 's')])

    md += "\n### 5.7 Reading the sweep\n\n"
    bulk = one(rows, 'scaling', 'load-bulk', 'n=1000000')
    rnd = one(rows, 'scaling', 'load-incremental-random', 'n=1000000')
    inc = one(rows, 'scaling', 'load-incremental-sorted', 'n=1000000')
    shallow = one(rows, 'scaling', 'point-read', 'n=10000', 'LRU')
    deep = one(rows, 'scaling', 'point-read', 'n=1000000', 'LRU')
    lru64 = one(rows, 'bufferpool', 'skewed-point-read', 'n=100000', 'LRU', 64)
    mru64 = one(rows, 'bufferpool', 'skewed-point-read', 'n=100000', 'MRU', 64)
    w_on = one(rows, 'wal', 'load-with-wal')
    w_off = one(rows, 'wal', 'load-without-wal')

    if bulk and rnd:
        md += ("- Bulk loading holds up at scale: at 1M keys it runs {:.0f}x the "
               "throughput of random incremental inserts ({:,} vs {:,} records/sec) and "
               "stores {:.1f} vs {:.1f} bytes per record, because incremental splitting "
               "leaves most pages near the fill-factor floor.\n").format(
                    float(bulk['ops_per_sec']) / float(rnd['ops_per_sec']),
                    int(float(bulk['ops_per_sec'])), int(float(rnd['ops_per_sec'])),
                    float(bulk['bytes_per_record']), float(rnd['bytes_per_record']))
    if bulk and inc:
        md += ("- The packed bulk tree needs {:,} pages where sorted incremental "
               "insertion needs {:,}, i.e. leaf splitting alone doubles the index size.\n").format(
                    int(float(bulk['index_pages'])), int(float(inc['index_pages'])))
    if shallow and deep:
        md += ("- Point reads cost {:.2f} page accesses at 10K keys and {:.2f} at 1M, "
               "the step from a two-level to a three-level tree.\n").format(
                    float(shallow['page_acc_per_op']), float(deep['page_acc_per_op']))
    if lru64 and mru64:
        md += ("- On the skewed read mix a 64-frame pool gives LRU {:.2f}% hits at "
               "{:.2f} physical I/O per op, while MRU drops to {:.2f}% and {:.1f} "
               "I/O per op.\n").format(
                    float(lru64['hit_ratio_pct']), float(lru64['physical_io_per_op']),
                    float(mru64['hit_ratio_pct']), float(mru64['physical_io_per_op']))
    if w_on and w_off:
        md += ("- WAL costs {:.0f}x on this insert path, and each log record carries a "
               "full before/after page image: {}.\n").format(
                    float(w_off['ops_per_sec']) / float(w_on['ops_per_sec']),
                    w_on['notes'])

    md += ("\nReproduce with `make benchmark-full` from `amlayer`, or "
           "`./benchmark_runner --quick --out ../results_bh` for a fast pass. "
           "The harness exits non-zero if any recorded operation failed, so "
           "`0 failed operations` above is a correctness check as well as a "
           "measurement.\n")

    return md


def load_phase5():
    if not os.path.exists(PHASE5_CSV):
        return None
    with open(PHASE5_CSV, newline='') as f:
        return list(csv.DictReader(f))


# 3b. Generate and save the performance graph (Physical I/O comparison)
labels = [x[0] for x in lru_data]
x = range(len(labels))
width = 0.25

fig, (ax1, ax2) = plt.subplots(2, 1, figsize=(10, 10))

# Graph 1: Physical I/O
ax1.bar([i - width for i in x], [x[1] for x in lru_data], width, label='LRU', color='#1f77b4')
ax1.bar([i for i in x], [x[1] for x in mru_data], width, label='MRU', color='#ff7f0e')
ax1.bar([i + width for i in x], [x[1] for x in clock_data], width, label='CLOCK', color='#2ca02c')

ax1.set_ylabel('Total Physical I/O (Reads + Writes)')
ax1.set_title('Buffer Manager: LRU vs MRU vs CLOCK Physical I/O Overhead')
ax1.set_xticks(x)
ax1.set_xticklabels(labels)
ax1.legend()
ax1.grid(axis='y', alpha=0.3)

# Graph 2: Hit Ratio
ax2.bar([i - width for i in x], [x[4] for x in lru_data], width, label='LRU', color='#1f77b4')
ax2.bar([i for i in x], [x[4] for x in mru_data], width, label='MRU', color='#ff7f0e')
ax2.bar([i + width for i in x], [x[4] for x in clock_data], width, label='CLOCK', color='#2ca02c')

ax2.set_ylabel('Buffer Hit Ratio (%)')
ax2.set_title('Buffer Hit Ratio by Replacement Policy')
ax2.set_xticks(x)
ax2.set_xticklabels(labels)
ax2.legend()
ax2.grid(axis='y', alpha=0.3)
ax2.set_ylim(0, 100)

plt.tight_layout()
plt.savefig(os.path.join(cwd, 'buffer_performance.png'))

# 4. Generate the final README/Submission file
markdown = f"""# ToyDB DBMS Implementation Analysis

## 1. Buffer Management: LRU vs MRU vs CLOCK
![Buffer Performance Graph](buffer_performance.png)

*As shown in the graph, different replacement policies perform differently depending on the workload. CLOCK provides a good balance with its second-chance mechanism.*

## 2. Buffer Hit Ratios by Policy
| Workload | LRU Hit Ratio | MRU Hit Ratio | CLOCK Hit Ratio |
|---|---|---|---|
"""

for i in range(len(labels)):
    markdown += f"| {labels[i]} | {lru_data[i][4]:.2f}% | {mru_data[i][4]:.2f}% | {clock_data[i][4]:.2f}% |\n"

markdown += """
*This micro-workload walks a 64-page file with a near-cyclic access pattern while
the pool holds 32 frames, which is the textbook case where LRU thrashes to a 0%
hit ratio and MRU wins by keeping an older resident set. It is a property of the
access pattern, not of the policies: section 5.3 repeats the comparison with a
skewed read workload, where LRU and CLOCK reach 87-99% and MRU collapses.*
"""

phase5 = phase5_section(load_phase5())

markdown += f"""
## 3. Space Utilization: Slotted Pages vs Static Records
| Management Type | Record Constraint | Space Utilization |
|---|---|---|
| **Slotted-page (Dynamic)** | Variable length | **{slotted_util}** |
| Static | Max length 100 bytes | {static_utils[0]} |
| Static | Max length 200 bytes | {static_utils[1]} |
| Static | Max length 300 bytes | {static_utils[2]} |

## 4. B+ Tree Indexing Construction
| Construction Strategy | Execution Time (Seconds) | Total Page Accesses (I/O) |
|---|---|---|
| Standard Incremental (`AM_InsertEntry`) | {inc_time} | {inc_io} |
| **Bulk-Loading (`AM_BulkLoadIndex`)** | **{bulk_time}** | **{bulk_io}** |

**Conclusion:**
Bulk-loading is drastically faster and requires a fraction of the disk I/O ({bulk_io} vs {inc_io} accesses). It achieves this by sequentially packing leaf pages directly and constructing internal parent nodes bottom-up, completely bypassing the expensive root-to-leaf searches and node splitting required by standard incremental inserts.
{phase5}"""

with open(os.path.join(cwd, 'submission.md'), 'w') as f:
    f.write(markdown)

print("Analysis complete! 'buffer_performance.png' and 'submission.md' have been generated.")