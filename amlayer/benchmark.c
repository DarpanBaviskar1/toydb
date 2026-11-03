/* benchmark.c: Phase 5 benchmarking harness.
 *
 * Builds B+ tree indexes at several record counts, replays three real-world
 * access patterns (TPC-C style OLTP, social feed, append-only log), sweeps the
 * buffer-pool and fill-factor knobs, measures WAL overhead, and writes CSV and
 * JSON artifacts plus the data injected into dashboard_template.html.
 *
 * "make benchmark-run" from the amlayer directory runs the full suite;
 * "./benchmark_runner --quick" is a fast pass over the small sizes.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <errno.h>
#include <time.h>
#include <dirent.h>
#include <sys/stat.h>
#include <sys/time.h>

#include "am.h"
#include "pf.h"
#include "testam.h"
#include "../pflayer/wal.h"

extern int AM_DeleteEntry(int file_desc, char attr_type, int attr_length,
		char *value, int rec_id);
extern int AM_InsertEntry(int file_desc, char attr_type, int attr_length,
		char *value, int rec_id);
extern int AM_OpenIndexScan(int file_desc, char attr_type, int attr_length,
		int op, char *value);
extern int AM_CloseIndexScan(int scan_desc);
extern int AM_FindNextEntry(int scan_desc);

#define KEY_TYPE INT_TYPE
#define KEY_LEN  sizeof(int)
/* A paged file page is PF_PAGE_SIZE of data prefixed by one int (the next-free
   page link); the file itself starts with a two-int header (PFhdr_str). */
#define ONDISK_PAGE (PF_PAGE_SIZE + (int)sizeof(int))
#define PF_HDR_BYTES (2L * (long)sizeof(int))

#define MAX_METRICS 6000
#define MAX_SIZES 8

enum load_mode { LOAD_RANDOM, LOAD_SORTED, LOAD_BULK };

typedef struct {
	int quick;
	long sizes[MAX_SIZES];
	int nsizes;
	long workload_records;
	int workload_ops;
	int pool;
	int fill_factor;
	int point_ops;
	int pool_sizes[8];
	int npool_sizes;
	int wal_records;
	unsigned long long seed;
	char results_dir[256];
	char template_path[256];
	int keep_scratch;
} Config;

static Config cfg;
static char scratch_base[512];
static long total_errors;

/* ----------------------------------------------------------- metric table */

typedef struct {
	char section[24];
	char dataset[48];
	char test[48];
	char policy[8];
	char notes[160];
	long records;
	long ops;
	long returned;
	long lreads, preads, lwrites, pwrites, hits, misses;
	long index_pages;
	int pool;
	int fill_factor;
	double secs;
} Metric;

static Metric metrics[MAX_METRICS];
static int nmetrics;

typedef struct {
	const char *section;
	const char *dataset;
	const char *test;
	const char *policy;
	long records;
	long ops;
	long returned;
	long index_pages;
	int pool;
	int fill_factor;
	const char *notes;
} Meta;

static double now_seconds(void)
{
	struct timespec ts;

	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (double)ts.tv_sec + (double)ts.tv_nsec / 1.0e9;
}

static long clamp_l(long v, long lo, long hi)
{
	if (v < lo)
		return lo;
	if (v > hi)
		return hi;
	return v;
}

static double hit_ratio_of(long hits, long misses)
{
	if (hits + misses <= 0)
		return 0.0;
	return 100.0 * (double)hits / (double)(hits + misses);
}

static double per_op(long numerator, long ops)
{
	return ops > 0 ? (double)numerator / (double)ops : 0.0;
}

/* ------------------------------------------------------------------- rng */

static unsigned long long rng_state;

static unsigned long long rng_next(void)
{
	unsigned long long z;

	rng_state += 0x9e3779b97f4a7c15ULL;
	z = rng_state;
	z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ULL;
	z = (z ^ (z >> 27)) * 0x94d049bb133111ebULL;
	return z ^ (z >> 31);
}

/* uniform integer in [lo, hi] inclusive */
static long rng_range(long lo, long hi)
{
	if (hi <= lo)
		return lo;
	return lo + (long)(rng_next() % ((unsigned long long)(hi - lo) + 1ULL));
}

static void rng_shuffle_int(int *a, long n)
{
	long i, j;
	int tmp;

	for (i = n - 1; i > 0; i--) {
		j = (long)(rng_next() % (unsigned long long)(i + 1));
		tmp = a[i];
		a[i] = a[j];
		a[j] = tmp;
	}
}

static void rng_shuffle_long(long *a, long n)
{
	long i, j, tmp;

	for (i = n - 1; i > 0; i--) {
		j = (long)(rng_next() % (unsigned long long)(i + 1));
		tmp = a[i];
		a[i] = a[j];
		a[j] = tmp;
	}
}

/* -------------------------------------------------------------- filesystem */

static void ensure_dir(const char *path)
{
	char parent[512];
	char *slash;

	if (mkdir(path, 0775) == 0 || errno == EEXIST)
		return;
	snprintf(parent, sizeof(parent), "%s", path);
	slash = strrchr(parent, '/');
	if (slash != NULL && slash != parent) {
		*slash = '\0';
		ensure_dir(parent);
		(void)mkdir(path, 0775);
	}
}

/* A paged file is an 8-byte header followed by one int plus PF_PAGE_SIZE per
   page; recover the page count from the file length. */
static long file_pages(const char *path)
{
	struct stat st;

	if (stat(path, &st) != 0)
		return -1;
	return ((long)st.st_size - PF_HDR_BYTES) / ONDISK_PAGE;
}

/* --------------------------------------------------------- metric recording */

static void emit_metric(Meta *m, double secs, long lreads, long preads,
		long lwrites, long pwrites, long hits, long misses)
{
	Metric *mt;

	if (nmetrics >= MAX_METRICS) {
		fprintf(stderr, "metric table full (%d entries)\n", MAX_METRICS);
		return;
	}
	mt = &metrics[nmetrics++];
	snprintf(mt->section, sizeof(mt->section), "%s", m->section);
	snprintf(mt->dataset, sizeof(mt->dataset), "%s", m->dataset);
	snprintf(mt->test, sizeof(mt->test), "%s", m->test);
	snprintf(mt->policy, sizeof(mt->policy), "%s", m->policy);
	snprintf(mt->notes, sizeof(mt->notes), "%s",
			m->notes == NULL ? "" : m->notes);
	mt->records = m->records;
	mt->ops = m->ops;
	mt->returned = m->returned;
	mt->index_pages = m->index_pages;
	mt->pool = m->pool;
	mt->fill_factor = m->fill_factor;
	mt->secs = secs;
	mt->lreads = lreads;
	mt->preads = preads;
	mt->lwrites = lwrites;
	mt->pwrites = pwrites;
	mt->hits = hits;
	mt->misses = misses;

	printf("%-11s %-13s %-24s %-6s pool=%-4d ops=%-8ld secs=%8.4f "
			"acc/op=%7.2f phys/op=%6.2f hit=%5.1f%% pages=%-7ld %s\n",
			mt->section, mt->dataset, mt->test, mt->policy, mt->pool,
			mt->ops, mt->secs,
			per_op(lreads + lwrites, mt->ops),
			per_op(preads + pwrites, mt->ops),
			hit_ratio_of(hits, misses), mt->index_pages, mt->notes);
}

typedef struct {
	PFStats stats;
	double t;
} Mark;

static void mark(Mark *m)
{
	PF_GetStats(&m->stats);
	m->t = now_seconds();
}

static void emit_between(Meta *m, Mark *s, Mark *e)
{
	emit_metric(m, e->t - s->t,
			e->stats.logical_reads - s->stats.logical_reads,
			e->stats.physical_reads - s->stats.physical_reads,
			e->stats.logical_writes - s->stats.logical_writes,
			e->stats.physical_writes - s->stats.physical_writes,
			e->stats.buffer_hits - s->stats.buffer_hits,
			e->stats.buffer_misses - s->stats.buffer_misses);
}

/* ---------------------------------------------------------------- index io */

/* Record ids are identity-mapped from the key so an update can delete exactly
   the entry it replaces. */
static int key_to_recid(int key)
{
	return key;
}

static void index_file(char *out, size_t outlen, const char *tag)
{
	snprintf(out, outlen, "%s/%s.0", scratch_base, tag);
}

static void index_base(char *out, size_t outlen, const char *tag)
{
	snprintf(out, outlen, "%s/%s", scratch_base, tag);
}

static void remove_index(const char *tag)
{
	char path[600];
	char base[600];

	index_file(path, sizeof(path), tag);
	index_base(base, sizeof(base), tag);
	remove(path);
	remove(base);
}

/* Create an empty index with the configured fill factor and return it open. */
static int create_and_open(const char *tag, int policy)
{
	char base[600];
	char path[600];
	int fd;
	int err;

	index_base(base, sizeof(base), tag);
	index_file(path, sizeof(path), tag);
	remove_index(tag);
	err = AM_CreateIndexWithOptions(base, 0, KEY_TYPE, KEY_LEN, 0,
			(short)cfg.fill_factor, 1, 0);
	if (err != AME_OK) {
		fprintf(stderr, "create index %s failed: AM=%d PF=%d\n",
				tag, err, PFerrno);
		total_errors++;
		return -1;
	}
	fd = PF_OpenFile(path, policy);
	if (fd < 0) {
		fprintf(stderr, "open index %s failed: %d\n", path, fd);
		total_errors++;
		return -1;
	}
	return fd;
}

static int open_index(const char *tag, int policy)
{
	char path[600];
	int fd;

	index_file(path, sizeof(path), tag);
	fd = PF_OpenFile(path, policy);
	if (fd < 0) {
		fprintf(stderr, "open index %s failed: %d\n", path, fd);
		total_errors++;
	}
	return fd;
}

static void insert_keys(int fd, const int *keys, long n, long *errors)
{
	long i;

	*errors = 0;
	for (i = 0; i < n; i++) {
		if (AM_InsertEntry(fd, KEY_TYPE, KEY_LEN, (char *)&keys[i],
				key_to_recid(keys[i])) != AME_OK) {
			(*errors)++;
			if (*errors == 1)
				fprintf(stderr, "insert failed at key %d: AM=%d PF=%d\n",
						keys[i], AM_Errno, PFerrno);
		}
	}
}

/* Sample the tree and count keys whose recorded recid still matches, which
   checks both presence and payload. */
static long verify_matches(int fd, const int *keys, long n, long sample)
{
	long i;
	long ok = 0;
	long step = n / sample;

	if (step < 1)
		step = 1;
	sample = n / step;
	for (i = 0; i < sample && i * step < n; i++) {
		int sd;
		int key = keys[(int)(i * step)];
		int recid;

		sd = AM_OpenIndexScan(fd, KEY_TYPE, KEY_LEN, EQUAL, (char *)&key);
		if (sd < 0) {
			total_errors++;
			continue;
		}
		recid = AM_FindNextEntry(sd);
		AM_CloseIndexScan(sd);
		if (recid == key_to_recid(key))
			ok++;
	}
	return ok;
}

static long range_read(int fd, int low, long cap)
{
	int sd;
	int r;
	long got = 0;

	sd = AM_OpenIndexScan(fd, KEY_TYPE, KEY_LEN, GREATER_THAN_EQUAL,
			(char *)&low);
	if (sd < 0)
		return -1;
	while (got < cap) {
		r = AM_FindNextEntry(sd);
		if (r == AME_EOF)
			break;
		if (r < 0) {
			AM_CloseIndexScan(sd);
			return -1;
		}
		got++;
	}
	AM_CloseIndexScan(sd);
	return got;
}

static long full_scan(int fd)
{
	int sd;
	int r;
	long got = 0;

	sd = AM_OpenIndexScan(fd, KEY_TYPE, KEY_LEN, ALL, NULL);
	if (sd < 0)
		return -1;
	for (;;) {
		r = AM_FindNextEntry(sd);
		if (r == AME_EOF)
			break;
		if (r < 0) {
			AM_CloseIndexScan(sd);
			return -1;
		}
		got++;
	}
	AM_CloseIndexScan(sd);
	return got;
}

/* PF_CloseFile refuses to release a file while one of its pages is still
   fixed, and PFerrno then stays set for whoever looks next. Report it here so a
   leaked fix is attributed to the phase that caused it rather than showing up
   as a bogus error in the following phase. */
static void close_index(const char *tag, int fd)
{
	int rc;

	if (fd < 0)
		return;
	rc = PF_CloseFile(fd);
	if (rc != 0) {
		fprintf(stderr, "close %s left a page fixed: PF=%d\n",
				tag ? tag : "?", PFerrno);
		total_errors++;
	}
}

/* ------------------------------------------------------------- dataset io */

/* Writes the "<key> <recid>" pairs AM_BulkLoadIndex expects, in key order. */
static int write_sorted_file(const char *path, long n)
{
	FILE *f;
	long i;

	f = fopen(path, "w");
	if (f == NULL) {
		fprintf(stderr, "cannot write dataset %s: %s\n", path,
				strerror(errno));
		return -1;
	}
	for (i = 1; i <= n; i++) {
		if (fprintf(f, "%d %d\n", (int)i, key_to_recid((int)i)) < 0) {
			fprintf(stderr, "cannot write dataset %s\n", path);
			fclose(f);
			return -1;
		}
	}
	if (fclose(f) != 0) {
		fprintf(stderr, "cannot finish dataset %s: %s\n", path,
				strerror(errno));
		return -1;
	}
	return 0;
}

static int *alloc_keys(long n)
{
	int *keys;
	long i;

	keys = (int *)malloc((size_t)n * sizeof(int));
	if (keys == NULL) {
		fprintf(stderr, "out of memory for %ld keys\n", n);
		return NULL;
	}
	for (i = 0; i < n; i++)
		keys[i] = (int)(i + 1);
	return keys;
}

/* Build tag from an already sorted dataset, uninstrumented. */
static int build_bulk_index(const char *tag, const char *sorted_path)
{
	int fd;
	int err;

	fd = create_and_open(tag, PF_LRU);
	if (fd < 0)
		return -1;
	err = AM_BulkLoadIndex(fd, (char *)sorted_path);
	close_index(tag, fd);
	if (err != AME_OK) {
		fprintf(stderr, "bulk load %s failed: %d\n", tag, err);
		return -1;
	}
	return 0;
}

/* ---------------------------------------------------- 1. multi-size scaling */

static void load_phase(const char *dataset, const char *tag, const char *test,
		long n, int mode, int *keys, const char *sorted_path)
{
	char path[600];
	char notes[160];
	Meta m;
	Mark s, e;
	int fd;
	long errors = 0;
	long pages;
	long verified = -1;
	long sample;

	fd = create_and_open(tag, PF_LRU);
	if (fd < 0)
		return;

	mark(&s);
	if (mode == LOAD_BULK) {
		if (AM_BulkLoadIndex(fd, (char *)sorted_path) != AME_OK) {
			errors = 1;
			fprintf(stderr, "bulk load %s failed: AM=%d PF=%d\n",
					tag, AM_Errno, PFerrno);
		}
	} else {
		insert_keys(fd, keys, n, &errors);
	}
	mark(&e);
	close_index(tag, fd);

	index_file(path, sizeof(path), tag);
	pages = file_pages(path);

	verified = -1;
	sample = clamp_l(n / 50, 50, 2000);
	if (keys != NULL) {
		fd = open_index(tag, PF_LRU);
		if (fd >= 0) {
			verified = verify_matches(fd, keys, n, sample);
			close_index(tag, fd);
		}
	} else {
		sample = 0;
	}
	total_errors += errors;

	snprintf(notes, sizeof(notes),
			"rec/secs=%.0f errors=%ld verified=%ld/%ld b/record=%.1f",
			(e.t - s.t) > 0 ? (double)n / (e.t - s.t) : 0.0,
			errors, verified, sample,
			pages > 0 ? (double)pages * ONDISK_PAGE / (double)n : 0.0);

	memset(&m, 0, sizeof(m));
	m.section = "scaling";
	m.dataset = dataset;
	m.test = test;
	m.policy = "LRU";
	m.records = n;
	m.ops = n;
	m.returned = verified;
	m.index_pages = pages;
	m.pool = cfg.pool;
	m.fill_factor = cfg.fill_factor;
	m.notes = notes;
	emit_between(&m, &s, &e);
}

static void point_read_phase(const char *dataset, const char *tag, long n)
{
	static const int policies[3] = { PF_LRU, PF_MRU, PF_CLOCK };
	static const char *policy_names[3] = { "LRU", "MRU", "CLOCK" };
	char path[600];
	char notes[160];
	Meta m;
	Mark s, e;
	long ops;
	long pages;
	int p;

	ops = clamp_l(cfg.point_ops, 200, 50000);
	index_file(path, sizeof(path), tag);
	pages = file_pages(path);
	for (p = 0; p < 3; p++) {
		int fd;
		long i;
		long found = 0;

		PF_Init(cfg.pool);
		fd = open_index(tag, policies[p]);
		if (fd < 0)
			return;
		mark(&s);
		for (i = 0; i < ops; i++) {
			int key = (int)rng_range(1, n);
			int sd = AM_OpenIndexScan(fd, KEY_TYPE, KEY_LEN, EQUAL,
					(char *)&key);
			int recid;

			if (sd < 0) {
				total_errors++;
				continue;
			}
			recid = AM_FindNextEntry(sd);
			AM_CloseIndexScan(sd);
			if (recid == key_to_recid(key))
				found++;
		}
		mark(&e);
		close_index(tag, fd);
		snprintf(notes, sizeof(notes), "found=%ld/%ld", found, ops);
		memset(&m, 0, sizeof(m));
		m.section = "scaling";
		m.dataset = dataset;
		m.test = "point-read";
		m.policy = policy_names[p];
		m.records = n;
		m.ops = ops;
		m.returned = found;
		m.index_pages = pages;
		m.pool = cfg.pool;
		m.fill_factor = cfg.fill_factor;
		m.notes = notes;
		emit_between(&m, &s, &e);
	}
}

static void range_phase(const char *dataset, const char *tag, long n)
{
	static const long spans[3] = { 50, 500, 5000 };
	char path[600];
	char test[48];
	char notes[160];
	Meta m;
	Mark s, e;
	long pages;
	int fd;
	int sp;

	index_file(path, sizeof(path), tag);
	pages = file_pages(path);
	fd = open_index(tag, PF_LRU);
	if (fd < 0)
		return;
	for (sp = 0; sp < 3; sp++) {
		long iters = clamp_l(200000 / spans[sp], 20, 400);
		long got = 0;
		long i;

		mark(&s);
		for (i = 0; i < iters; i++) {
			long r = range_read(fd, (int)rng_range(1, n), spans[sp]);

			if (r < 0) {
				total_errors++;
				break;
			}
			got += r;
		}
		mark(&e);
		snprintf(test, sizeof(test), "range-read-%ld", spans[sp]);
		snprintf(notes, sizeof(notes), "iters=%ld ret/op=%.1f",
				iters, per_op(got, iters));
		memset(&m, 0, sizeof(m));
		m.section = "scaling";
		m.dataset = dataset;
		m.test = test;
		m.policy = "LRU";
		m.records = n;
		m.ops = iters;
		m.returned = got;
		m.index_pages = pages;
		m.pool = cfg.pool;
		m.fill_factor = cfg.fill_factor;
		m.notes = notes;
		emit_between(&m, &s, &e);
	}
	close_index(tag, fd);
}

static void scan_phase(const char *dataset, const char *tag, long n)
{
	char path[600];
	char notes[160];
	Meta m;
	Mark s, e;
	long pages, got;
	int fd;

	index_file(path, sizeof(path), tag);
	pages = file_pages(path);
	fd = open_index(tag, PF_LRU);
	if (fd < 0)
		return;
	mark(&s);
	got = full_scan(fd);
	mark(&e);
	close_index(tag, fd);
	if (got < 0) {
		total_errors++;
		got = 0;
	}
	snprintf(notes, sizeof(notes), "records-swept=%ld", got);
	memset(&m, 0, sizeof(m));
	m.section = "scaling";
	m.dataset = dataset;
	m.test = "full-scan";
	m.policy = "LRU";
	m.records = n;
	m.ops = got;
	m.returned = got;
	m.index_pages = pages;
	m.pool = cfg.pool;
	m.fill_factor = cfg.fill_factor;
	m.notes = notes;
	emit_between(&m, &s, &e);
}

static void delete_phase(const char *dataset, const char *tag, long n)
{
	char path[600];
	char notes[160];
	Meta m;
	Mark s, e;
	int *keys;
	int fd;
	long delete_count;
	long i;
	long pages;
	long errors = 0;
	long sample;
	long gone = 0;
	long still_there = 0;
	long scan_failed = 0;

	keys = alloc_keys(n);
	if (keys == NULL)
		return;
	delete_count = clamp_l(n / 5, 200, 200000);
	rng_shuffle_int(keys, n);

	fd = open_index(tag, PF_LRU);
	if (fd < 0) {
		free(keys);
		return;
	}
	mark(&s);
	for (i = 0; i < delete_count; i++) {
		if (AM_DeleteEntry(fd, KEY_TYPE, KEY_LEN, (char *)&keys[i],
				key_to_recid(keys[i])) != AME_OK) {
			errors++;
			if (errors == 1)
				fprintf(stderr, "delete failed at key %d: AM=%d PF=%d\n",
						keys[i], AM_Errno, PFerrno);
		}
	}
	mark(&e);
	index_file(path, sizeof(path), tag);
	pages = file_pages(path);

	sample = clamp_l(delete_count / 20, 50, 2000);
	for (i = 0; i < sample; i++) {
		int key = keys[(int)i];
		int sd = AM_OpenIndexScan(fd, KEY_TYPE, KEY_LEN, EQUAL,
				(char *)&key);
		int recid;

		if (sd < 0) {
			scan_failed++;
			continue;
		}
		recid = AM_FindNextEntry(sd);
		AM_CloseIndexScan(sd);
		if (recid == AME_EOF)
			gone++;
		else
			still_there++;
	}
	close_index(tag, fd);
	total_errors += errors + scan_failed;
	snprintf(notes, sizeof(notes),
			"deleted=%ld errors=%ld absent=%ld/%ld scanfail=%ld %s",
			delete_count, errors, gone, sample, scan_failed,
			still_there == 0 && scan_failed == 0 ? "verify=ok"
				: "verify=STILL-PRESENT");
	memset(&m, 0, sizeof(m));
	m.section = "scaling";
	m.dataset = dataset;
	m.test = "delete-20pct";
	m.policy = "LRU";
	m.records = n;
	m.ops = delete_count;
	m.returned = gone;
	m.index_pages = pages;
	m.pool = cfg.pool;
	m.fill_factor = cfg.fill_factor;
	m.notes = notes;
	emit_between(&m, &s, &e);
	free(keys);
}

static void bench_scaling(void)
{
	int si;

	printf("\n=== 1. Multi-size scaling: load, point, range, scan, delete ===\n");
	for (si = 0; si < cfg.nsizes; si++) {
		long n = cfg.sizes[si];
		char dataset[48];
		char tag[64];
		char sorted[600];
		int *keys;

		snprintf(dataset, sizeof(dataset), "n=%ld", n);
		snprintf(sorted, sizeof(sorted), "%s/scale_%ld.txt", scratch_base, n);
		printf("--- %s ---\n", dataset);

		keys = alloc_keys(n);
		if (keys == NULL)
			return;
		if (write_sorted_file(sorted, n) != 0) {
			free(keys);
			return;
		}

		PF_Init(cfg.pool);
		rng_shuffle_int(keys, n);
		snprintf(tag, sizeof(tag), "scale_%ld_rnd", n);
		load_phase(dataset, tag, "load-incremental-random", n, LOAD_RANDOM,
				keys, sorted);
		remove_index(tag);

		free(keys);
		keys = alloc_keys(n);
		if (keys == NULL)
			return;
		snprintf(tag, sizeof(tag), "scale_%ld_sorted", n);
		load_phase(dataset, tag, "load-incremental-sorted", n, LOAD_SORTED,
				keys, sorted);
		remove_index(tag);

		snprintf(tag, sizeof(tag), "scale_%ld_bulk", n);
		load_phase(dataset, tag, "load-bulk", n, LOAD_BULK, keys, sorted);
		point_read_phase(dataset, tag, n);
		range_phase(dataset, tag, n);
		scan_phase(dataset, tag, n);
		delete_phase(dataset, tag, n);
		remove_index(tag);
		remove(sorted);
		free(keys);
	}
}

/* ----------------------------------------- 2. buffer pool / policy sweep */

/* 80% of the reads hit the hottest 5% of the key space, which is roughly what
   an OLTP working set looks like. */
static void bench_bufferpool(void)
{
	static const int policies[3] = { PF_LRU, PF_MRU, PF_CLOCK };
	static const char *policy_names[3] = { "LRU", "MRU", "CLOCK" };
	long n = cfg.workload_records;
	char dataset[48];
	char tag[64];
	char sorted[600];
	char notes[160];
	Meta m;
	Mark s, e;
	long ops;
	int pi;

	printf("\n=== 2. Buffer pool size x replacement policy ===\n");
	snprintf(dataset, sizeof(dataset), "n=%ld", n);
	snprintf(tag, sizeof(tag), "pool_%ld", n);
	snprintf(sorted, sizeof(sorted), "%s/pool_%ld.txt", scratch_base, n);
	if (write_sorted_file(sorted, n) != 0)
		return;
	PF_Init(cfg.pool);
	if (build_bulk_index(tag, sorted) != 0) {
		remove(sorted);
		return;
	}
	remove(sorted);

	ops = clamp_l(cfg.point_ops * 2L, 2000, 60000);
	for (pi = 0; pi < cfg.npool_sizes; pi++) {
		int pool = cfg.pool_sizes[pi];
		int p;

		for (p = 0; p < 3; p++) {
			int fd;
			long i;
			long found = 0;
			char ifile[600];

			/* PF_Init reaps the pool, so each row starts cold at
			   exactly "pool" buffers. */
			PF_Init(pool);
			fd = open_index(tag, policies[p]);
			if (fd < 0) {
				total_errors++;
				break;
			}
			mark(&s);
			for (i = 0; i < ops; i++) {
				long key;
				int probe;
				int sd;
				int recid;

				key = rng_range(1, 100) <= 80
					? rng_range(1, n / 20) : rng_range(1, n);
				probe = (int)key;
				sd = AM_OpenIndexScan(fd, KEY_TYPE, KEY_LEN, EQUAL,
						(char *)&probe);
				if (sd < 0) {
					total_errors++;
					continue;
				}
				recid = AM_FindNextEntry(sd);
				AM_CloseIndexScan(sd);
				if (recid == key_to_recid(probe))
					found++;
			}
			mark(&e);
			close_index(tag, fd);
			snprintf(notes, sizeof(notes),
					"found=%ld/%ld phys-rd=%ld", found, ops,
					(long)(e.stats.physical_reads
						- s.stats.physical_reads));
			memset(&m, 0, sizeof(m));
			m.section = "bufferpool";
			m.dataset = dataset;
			m.test = "skewed-point-read";
			m.policy = policy_names[p];
			m.records = n;
			m.ops = ops;
			m.returned = found;
			index_file(ifile, sizeof(ifile), tag);
			m.index_pages = file_pages(ifile);
			m.pool = pool;
			m.fill_factor = cfg.fill_factor;
			m.notes = notes;
			emit_between(&m, &s, &e);
		}
	}
	remove_index(tag);
}

/* --------------------------------------------------- 3. fill factor sweep */

/* Entries per leaf, as the AM layer will really use them. The configured
   maxKeys is derived from a per-entry cost of (key + 4) bytes, but a leaf also
   spends (4 + 2) bytes per record in its recId area, so the physical space
   caps the page well before a high fill factor is reached. *capped is set when
   that physical ceiling, not the requested fill factor, is what binds. */
static long leaf_capacity(int fill_pct, int *capped)
{
	long formula = (PF_PAGE_SIZE - AM_sint - AM_si) / (AM_si + (int)KEY_LEN);
	long configured = (formula * fill_pct) / 100;
	long physical = (PF_PAGE_SIZE - AM_sl) /
			((int)KEY_LEN + 2 * AM_ss + AM_si);

	if ((configured % 2) != 0)
		configured--;
	if (configured < 2)
		configured = 2;
	if (capped != NULL)
		*capped = configured > physical;
	return configured < physical ? configured : physical;
}

static void bench_fillfactor(void)
{
	static const int fills[3] = { 50, 70, 90 };
	long n = cfg.workload_records;
	char dataset[48];
	char tag[64];
	char path[600];
	char notes[160];
	Meta m;
	Mark s, e;
	int *keys;
	int fi;
	int saved_fill;
	long reads;

	printf("\n=== 3. Fill factor: space usage vs read amplification ===\n");
	snprintf(dataset, sizeof(dataset), "n=%ld", n);
	snprintf(tag, sizeof(tag), "fill_%ld", n);
	keys = alloc_keys(n);
	if (keys == NULL)
		return;
	reads = clamp_l(cfg.point_ops / 4, 500, 8000);
	saved_fill = cfg.fill_factor;

	for (fi = 0; fi < 3; fi++) {
		int fd;
		int i;
		long pages;
		long found = 0;
		long errors = 0;
		long cap;
		int capped;

		cap = leaf_capacity(fills[fi], &capped);
		cfg.fill_factor = fills[fi];
		PF_Init(cfg.pool);
		fd = create_and_open(tag, PF_LRU);
		if (fd < 0)
			break;
		mark(&s);
		insert_keys(fd, keys, n, &errors);
		mark(&e);
		close_index(tag, fd);
		total_errors += errors;
		index_file(path, sizeof(path), tag);
		pages = file_pages(path);

		memset(&m, 0, sizeof(m));
		m.section = "fillfactor";
		m.dataset = dataset;
		m.test = "load-sorted";
		m.policy = "LRU";
		m.records = n;
		m.ops = n;
		m.index_pages = pages;
		m.pool = cfg.pool;
		m.fill_factor = fills[fi];
		snprintf(notes, sizeof(notes),
				"errors=%ld b/record=%.1f keys/page=%.1f cap=%ld%s",
				errors, pages > 0 ? (double)pages * ONDISK_PAGE / (double)n : 0.0,
				pages > 0 ? (double)n / (double)pages : 0.0,
				cap, capped ? " (space-capped)" : "");
		m.notes = notes;
		emit_between(&m, &s, &e);

		PF_Init(cfg.pool);
		fd = open_index(tag, PF_LRU);
		if (fd < 0)
			break;
		mark(&s);
		for (i = 0; i < reads; i++) {
			int key = (int)rng_range(1, n);
			int sd = AM_OpenIndexScan(fd, KEY_TYPE, KEY_LEN, EQUAL,
					(char *)&key);
			int recid;

			if (sd < 0) {
				total_errors++;
				continue;
			}
			recid = AM_FindNextEntry(sd);
			AM_CloseIndexScan(sd);
			if (recid == key_to_recid(key))
				found++;
		}
		mark(&e);
		close_index(tag, fd);

		memset(&m, 0, sizeof(m));
		m.section = "fillfactor";
		m.dataset = dataset;
		m.test = "point-read";
		m.policy = "LRU";
		m.records = n;
		m.ops = reads;
		m.returned = found;
		m.index_pages = pages;
		m.pool = cfg.pool;
		m.fill_factor = fills[fi];
		snprintf(notes, sizeof(notes), "found=%ld/%ld", found, reads);
		m.notes = notes;
		emit_between(&m, &s, &e);
		remove_index(tag);
	}
	cfg.fill_factor = saved_fill;
	free(keys);
}

/* -------------------------------------------------------- 4. workloads */

#define OP_INSERT  'i'
#define OP_POINT   'p'
#define OP_RANGE   'r'
#define OP_UPDATE  'u'
#define NTYPES 5

typedef struct {
	char type;
	long key;
	long span;
} Op;

typedef struct {
	long ops, returned, errors;
	long lreads, preads, lwrites, pwrites, hits, misses;
	double secs;
} Agg;

static const char *type_name(int i)
{
	static const char *names[NTYPES] = {
		"op-insert", "op-point-read", "op-range-read", "op-update",
		"op-other"
	};

	return names[i];
}

static int type_slot(char t)
{
	switch (t) {
	case OP_INSERT: return 0;
	case OP_POINT:  return 1;
	case OP_RANGE:  return 2;
	case OP_UPDATE: return 3;
	default:        return 4;
	}
}

/* TPC-C flavoured: new-order inserts and order lookups dominate, with order
   status range scans and line-item updates. Fresh keys are above the indexed
   range so every insert really does extend the tree. */
static void gen_tpcc(Op *ops, int nops, long n)
{
	int i;
	long ninsert = 0;
	long slot = 0;
	long *keys;

	for (i = 0; i < nops; i++) {
		int roll = (int)rng_range(1, 100);

		if (roll <= 25) {
			ops[i].type = OP_INSERT;
			ninsert++;
		} else if (roll <= 80)
			ops[i].type = OP_POINT;
		else if (roll <= 92)
			ops[i].type = OP_RANGE;
		else
			ops[i].type = OP_UPDATE;
	}
	keys = (long *)malloc((size_t)(ninsert > 0 ? ninsert : 1) * sizeof(long));
	if (keys == NULL)
		return;
	for (i = 0; i < ninsert; i++)
		keys[i] = n + i + 1;
	rng_shuffle_long(keys, ninsert);
	for (i = 0; i < nops; i++) {
		switch (ops[i].type) {
		case OP_INSERT:
			ops[i].key = keys[slot++];
			break;
		case OP_POINT:
		case OP_UPDATE:
			ops[i].key = rng_range(1, n);
			break;
		case OP_RANGE:
			ops[i].key = rng_range(1, n);
			ops[i].span = rng_range(10, 100);
			break;
		default:
			break;
		}
	}
	free(keys);
}

/* Social feed: writes are new posts (near-monotonic ids with out-of-order
   arrival), reads are the newest slice of the timeline plus a few hot ids. */
static void gen_social(Op *ops, int nops, long n)
{
	int i;
	long ins = 0;
	long *slots;
	long block, tmp;
	long window = clamp_l(n / 50, 100, 5000);

	for (i = 0; i < nops; i++) {
		int roll = (int)rng_range(1, 100);

		if (roll <= 60) {
			ops[i].type = OP_INSERT;
			ops[i].key = n + (++ins);
			ops[i].span = 0;
		} else if (roll <= 85) {
			ops[i].type = OP_RANGE;
			ops[i].key = rng_range(clamp_l(n - window, 1, n), n);
			ops[i].span = rng_range(20, 100);
		} else {
			ops[i].type = OP_POINT;
			ops[i].key = rng_range(clamp_l(n - window, 1, n), n);
			ops[i].span = 1;
		}
	}
	/* Collect the insert positions, then reorder ids inside disjoint blocks of
	   32: out-of-order arrival without ever producing a duplicate key. */
	slots = (long *)malloc((size_t)(ins > 0 ? ins : 1) * sizeof(long));
	if (slots == NULL)
		return;
	{
		long k = 0;

		for (i = 0; i < nops; i++)
			if (ops[i].type == OP_INSERT)
				slots[k++] = i;
		ins = k;
	}
	for (block = 0; block + 32 <= ins; block += 32) {
		long j;

		for (j = block; j < block + 32; j++) {
			long s1 = slots[j];
			long s2 = slots[block + (long)(rng_next() % 32ULL)];

			tmp = ops[s1].key;
			ops[s1].key = ops[s2].key;
			ops[s2].key = tmp;
		}
	}
	free(slots);
}

/* Append-only log: monotonic event ids, occasional window scan over the newest
   slice, rare read of the head. */
static void gen_logging(Op *ops, int nops, long n)
{
	int i;
	long seq = 0;

	for (i = 0; i < nops; i++) {
		int roll = (int)rng_range(1, 100);

		if (roll <= 90) {
			ops[i].type = OP_INSERT;
			ops[i].key = n + (++seq);
		} else if (roll <= 98) {
			ops[i].type = OP_RANGE;
			ops[i].key = rng_range((long)(n * 0.9), n);
			ops[i].span = rng_range(100, 1000);
		} else {
			ops[i].type = OP_POINT;
			ops[i].key = n;
		}
	}
}

/* Execute the stream, accumulating counters per op type. The per-op marks read
   in-memory counters plus one vDSO clock, so instrumentation stays cheap
   against the page work it is measuring. */
static void run_op_stream(int fd, Op *ops, int nops, Agg *agg)
{
	int i;

	memset(agg, 0, NTYPES * sizeof(Agg));
	for (i = 0; i < nops; i++) {
		Op *op = &ops[i];
		Agg *a = &agg[type_slot(op->type)];
		Mark s, e;
		long returned = 0;
		int rc = AME_OK;
		int key = (int)op->key;

		mark(&s);
		switch (op->type) {
		case OP_INSERT:
			rc = AM_InsertEntry(fd, KEY_TYPE, KEY_LEN, (char *)&key,
					key_to_recid(key));
			returned = rc == AME_OK ? 1 : 0;
			break;
		case OP_POINT:
			{
				int sd = AM_OpenIndexScan(fd, KEY_TYPE, KEY_LEN,
						EQUAL, (char *)&key);
				int recid = -1;

				if (sd < 0) {
					rc = sd;
				} else {
					recid = AM_FindNextEntry(sd);
					AM_CloseIndexScan(sd);
					if (recid == AME_EOF)
						rc = 0;
					else if (recid < 0)
						rc = recid;
					returned = recid == key_to_recid(key) ? 1 : 0;
					if (rc == 0)
						rc = AME_OK;
				}
			}
			break;
		case OP_RANGE:
			{
				long got = range_read(fd, key, op->span);

				if (got < 0)
					rc = (int)got;
				else
					returned = got;
			}
			break;
		case OP_UPDATE:
			/* delete + reinsert the same key/recid pair; a recid that
			   moved would leave the old entry unfindable on retry. */
			rc = AM_DeleteEntry(fd, KEY_TYPE, KEY_LEN, (char *)&key,
					key_to_recid(key));
			if (rc == AME_OK)
				rc = AM_InsertEntry(fd, KEY_TYPE, KEY_LEN,
						(char *)&key, key_to_recid(key));
			returned = rc == AME_OK ? 1 : 0;
			break;
		default:
			rc = AME_INTERROR;
			break;
		}
		mark(&e);
		if (rc != AME_OK) {
			a->errors++;
			total_errors++;
			if (a->errors == 1)
				fprintf(stderr,
						"workload op failed (type=%c key=%ld): AM=%d PF=%d\n",
						op->type, op->key, AM_Errno, PFerrno);
		}
		a->ops++;
		a->returned += returned;
		a->lreads += e.stats.logical_reads - s.stats.logical_reads;
		a->preads += e.stats.physical_reads - s.stats.physical_reads;
		a->lwrites += e.stats.logical_writes - s.stats.logical_writes;
		a->pwrites += e.stats.physical_writes - s.stats.physical_writes;
		a->hits += e.stats.buffer_hits - s.stats.buffer_hits;
		a->misses += e.stats.buffer_misses - s.stats.buffer_misses;
		a->secs += e.t - s.t;
	}
}

static void emit_op_streams(const char *section, const char *dataset,
		long records, long index_pages, Agg *agg)
{
	Meta m;
	char notes[160];
	int i;

	memset(&m, 0, sizeof(m));
	m.section = section;
	m.dataset = dataset;
	m.policy = "LRU";
	m.records = records;
	m.index_pages = index_pages;
	m.pool = cfg.pool;
	m.fill_factor = cfg.fill_factor;
	for (i = 0; i < NTYPES; i++) {
		if (agg[i].ops == 0)
			continue;
		snprintf(notes, sizeof(notes),
				"ret/op=%.1f errs=%ld acc/op=%.2f phys/op=%.2f",
				per_op(agg[i].returned, agg[i].ops), agg[i].errors,
				per_op(agg[i].lreads + agg[i].lwrites, agg[i].ops),
				per_op(agg[i].preads + agg[i].pwrites, agg[i].ops));
		m.test = type_name(i);
		m.ops = agg[i].ops;
		m.returned = agg[i].returned;
		m.notes = notes;
		emit_metric(&m, agg[i].secs, agg[i].lreads, agg[i].preads,
				agg[i].lwrites, agg[i].pwrites, agg[i].hits,
				agg[i].misses);
	}
}

typedef void (*OpGen)(Op *ops, int nops, long n);

static void run_workload(const char *section, OpGen gen)
{
	long n = cfg.workload_records;
	int nops = cfg.workload_ops;
	char dataset[48];
	char tag[64];
	char sorted[600];
	char path[600];
	Op *ops;
	Agg agg[NTYPES];
	Mark s, e;
	Meta m;
	int fd;

	snprintf(dataset, sizeof(dataset), "n=%ld", n);
	snprintf(tag, sizeof(tag), "%s_%ld", section, n);
	snprintf(sorted, sizeof(sorted), "%s/%s_%ld.txt", scratch_base, section, n);
	printf("\n=== 4.%s workload: %ld indexed keys, %d ops ===\n",
			section, n, nops);

	if (write_sorted_file(sorted, n) != 0)
		return;
	PF_Init(cfg.pool);
	if (build_bulk_index(tag, sorted) != 0) {
		remove(sorted);
		return;
	}
	remove(sorted);

	ops = (Op *)calloc((size_t)nops, sizeof(Op));
	if (ops == NULL) {
		fprintf(stderr, "out of memory for op stream\n");
		return;
	}
	rng_state = cfg.seed + (unsigned long long)section[0];
	gen(ops, nops, n);

	PF_Init(cfg.pool);
	fd = open_index(tag, PF_LRU);
	if (fd < 0) {
		free(ops);
		return;
	}
	mark(&s);
	run_op_stream(fd, ops, nops, agg);
	mark(&e);
	index_file(path, sizeof(path), tag);
	emit_op_streams(section, dataset, n, file_pages(path), agg);

	memset(&m, 0, sizeof(m));
	m.section = section;
	m.dataset = dataset;
	m.test = "stream-total";
	m.policy = "LRU";
	m.records = n;
	m.ops = nops;
	m.index_pages = file_pages(path);
	m.pool = cfg.pool;
	m.fill_factor = cfg.fill_factor;
	m.notes = "mixed stream, end-to-end";
	emit_between(&m, &s, &e);

	close_index(tag, fd);
	free(ops);
	remove_index(tag);
}

/* ------------------------------------------------------------ 5. WAL cost */

static void bench_wal(int use_wal)
{
	long n = cfg.wal_records;
	char dataset[48];
	char tag[64];
	char path[600];
	char logpath[600];
	char notes[160];
	Meta m;
	Mark s, e;
	int *keys;
	int fd;
	long errors = 0;
	WAL_Stats ws;

	memset(&ws, 0, sizeof(ws));
	snprintf(dataset, sizeof(dataset), "n=%ld", n);
	snprintf(tag, sizeof(tag), "wal_%s", use_wal ? "on" : "off");
	printf("\n=== 5. WAL %s: random insert cost over %ld records ===\n",
			use_wal ? "enabled" : "disabled", n);

	PF_WAL_Shutdown();
	if (use_wal) {
		int err;

		snprintf(logpath, sizeof(logpath), "%s/wal_on.log", scratch_base);
		remove(logpath);
		err = PF_WAL_Init(logpath);
		if (err != WALE_OK) {
			fprintf(stderr, "PF_WAL_Init failed (%d); skipping WAL-on\n",
					err);
			return;
		}
	}
	keys = alloc_keys(n);
	if (keys == NULL)
		return;
	rng_shuffle_int(keys, n);
	PF_Init(cfg.pool);
	fd = create_and_open(tag, PF_LRU);
	if (fd < 0) {
		free(keys);
		return;
	}
	mark(&s);
	insert_keys(fd, keys, n, &errors);
	mark(&e);
	close_index(tag, fd);
	free(keys);

	WAL_GetStats(&ws);
	index_file(path, sizeof(path), tag);
	snprintf(notes, sizeof(notes),
			"errors=%ld log_mb=%.1f log_records=%d flushes=%d rec/record=%dB%s",
			errors, (double)ws.total_bytes / 1.0e6, ws.total_records,
			ws.flushes, (int)WAL_HEADER_SIZE + (int)PF_PAGE_SIZE,
			use_wal ? "" : " (WAL off)");
	total_errors += errors;

	memset(&m, 0, sizeof(m));
	m.section = "wal";
	m.dataset = dataset;
	m.test = use_wal ? "load-with-wal" : "load-without-wal";
	m.policy = "LRU";
	m.records = n;
	m.ops = n;
	m.index_pages = file_pages(path);
	m.pool = cfg.pool;
	m.fill_factor = cfg.fill_factor;
	m.notes = notes;
	emit_between(&m, &s, &e);

	if (use_wal) {
		PF_WAL_Shutdown();
		remove(logpath);
	}
	remove_index(tag);
}

/* -------------------------------------------------------------- artifacts */

static void csv_field(FILE *f, const char *s, int last)
{
	fputs("\"", f);
	for (; *s != '\0'; s++) {
		if (*s == '"')
			fputs("\"\"", f);
		else
			fputc(*s, f);
	}
	fputs(last ? "\"\n" : "\",", f);
}

static void write_csv(const char *path)
{
	FILE *f;
	int i;

	f = fopen(path, "w");
	if (f == NULL) {
		fprintf(stderr, "cannot write %s: %s\n", path, strerror(errno));
		return;
	}
	fputs("\"section\",\"dataset\",\"test\",\"policy\",\"pool\","
			"\"fill_factor\",\"records\",\"ops\",\"returned\",\"secs\","
			"\"ops_per_sec\",\"page_acc_per_op\",\"physical_io_per_op\","
			"\"hit_ratio_pct\",\"logical_reads\",\"physical_reads\","
			"\"logical_writes\",\"physical_writes\",\"buffer_hits\","
			"\"buffer_misses\",\"index_pages\",\"bytes_per_record\","
			"\"notes\"\n", f);
	for (i = 0; i < nmetrics; i++) {
		Metric *m = &metrics[i];
		double secs = m->secs > 0 ? m->secs : 1e-9;

		fprintf(f, "\"%s\",\"%s\",\"%s\",\"%s\",%d,%d,%ld,%ld,%ld,%.6f,"
				"%.2f,%.3f,%.3f,%.2f,%ld,%ld,%ld,%ld,%ld,%ld,%ld,%.2f,",
				m->section, m->dataset, m->test, m->policy, m->pool,
				m->fill_factor, m->records, m->ops, m->returned, secs,
				(double)m->ops / secs,
				per_op(m->lreads + m->lwrites, m->ops),
				per_op(m->preads + m->pwrites, m->ops),
				hit_ratio_of(m->hits, m->misses),
				m->lreads, m->preads, m->lwrites, m->pwrites,
				m->hits, m->misses, m->index_pages,
				m->records > 0
					? (double)m->index_pages * ONDISK_PAGE / (double)m->records
					: 0.0);
		csv_field(f, m->notes, 1);
	}
	fclose(f);
	printf("wrote %s (%d rows)\n", path, nmetrics);
}

static void json_string(FILE *f, const char *s)
{
	fputs("\"", f);
	for (; *s != '\0'; s++) {
		switch (*s) {
		case '"':  fputs("\\\"", f); break;
		case '\\': fputs("\\\\", f); break;
		case '\n': fputs("\\n", f); break;
		case '\t': fputs("\\t", f); break;
		/* The dashboard embeds this array in a <script> block, so a stray
		   angle bracket must not be able to close it early. */
		case '<':  fputs("\\u003c", f); break;
		case '>':  fputs("\\u003e", f); break;
		case '&':  fputs("\\u0026", f); break;
		default:   fputc(*s, f); break;
		}
	}
	fputs("\"", f);
}

static void write_metrics_json(FILE *f)
{
	int i;

	fputs("[\n", f);
	for (i = 0; i < nmetrics; i++) {
		Metric *m = &metrics[i];
		double secs = m->secs > 0 ? m->secs : 1e-9;

		if (i > 0)
			fputs(",\n", f);
		fprintf(f,
			"  {\"section\":");
		json_string(f, m->section);
		fprintf(f, ",\"dataset\":");
		json_string(f, m->dataset);
		fprintf(f, ",\"test\":");
		json_string(f, m->test);
		fprintf(f, ",\"policy\":");
		json_string(f, m->policy);
		fprintf(f, ",\"pool\":%d,\"fill\":%d,\"records\":%ld,\"ops\":%ld,"
				"\"returned\":%ld,\"secs\":%.6f,\"ops_per_sec\":%.2f,"
				"\"page_acc_per_op\":%.3f,\"physical_io_per_op\":%.3f,"
				"\"hit_ratio\":%.2f,\"logical_reads\":%ld,"
				"\"physical_reads\":%ld,\"logical_writes\":%ld,"
				"\"physical_writes\":%ld,\"buffer_hits\":%ld,"
				"\"buffer_misses\":%ld,\"index_pages\":%ld,"
				"\"bytes_per_record\":%.2f,\"notes\":",
				m->pool, m->fill_factor, m->records, m->ops,
				m->returned, secs, (double)m->ops / secs,
				per_op(m->lreads + m->lwrites, m->ops),
				per_op(m->preads + m->pwrites, m->ops),
				hit_ratio_of(m->hits, m->misses),
				m->lreads, m->preads, m->lwrites, m->pwrites,
				m->hits, m->misses, m->index_pages,
				m->records > 0
					? (double)m->index_pages * ONDISK_PAGE / (double)m->records
					: 0.0);
		json_string(f, m->notes);
		fputs("}", f);
	}
	fputs("\n]", f);
}

static void write_json(const char *path, const char *run_iso)
{
	FILE *f;
	int i;

	f = fopen(path, "w");
	if (f == NULL) {
		fprintf(stderr, "cannot write %s: %s\n", path, strerror(errno));
		return;
	}
	fprintf(f, "{\n  \"generated\": \"%s\",\n  \"config\": {\n"
			"    \"mode\": \"%s\",\n    \"sizes\": [",
			run_iso, cfg.quick ? "quick" : "full");
	for (i = 0; i < cfg.nsizes; i++)
		fprintf(f, "%s%ld", i ? ", " : "", cfg.sizes[i]);
	fprintf(f, "],\n    \"workload_records\": %ld,\n"
			"    \"workload_ops\": %d,\n    \"pool\": %d,\n"
			"    \"point_ops\": %d,\n    \"fill_factor\": %d,\n"
			"    \"wal_records\": %d,\n    \"seed\": %llu\n  },\n"
			"  \"metric_count\": %d,\n  \"failed_operations\": %ld,\n"
			"  \"metrics\": ",
			cfg.workload_records, cfg.workload_ops, cfg.pool,
			cfg.point_ops, cfg.fill_factor, cfg.wal_records, cfg.seed,
			nmetrics, total_errors);
	write_metrics_json(f);
	fputs("\n}\n", f);
	fclose(f);
	printf("wrote %s (%d metrics)\n", path, nmetrics);
}

/* Replace the __TOYDB_METRICS__ marker in the template with the metric array,
   so the dashboard carries its data and opens without a server. */
static int write_dashboard(const char *out_path)
{
	FILE *in;
	FILE *out;
	char line[8192];
	const char *marker = "__TOYDB_METRICS__";
	int replaced = 0;

	in = fopen(cfg.template_path, "r");
	if (in == NULL) {
		fprintf(stderr, "dashboard template %s not found (%s); "
				"results remain in CSV/JSON\n", cfg.template_path,
				strerror(errno));
		return -1;
	}
	out = fopen(out_path, "w");
	if (out == NULL) {
		fprintf(stderr, "cannot write %s: %s\n", out_path, strerror(errno));
		fclose(in);
		return -1;
	}
	while (fgets(line, sizeof(line), in) != NULL) {
		char *hit = strstr(line, marker);
		char *tail;

		if (hit == NULL) {
			fputs(line, out);
			continue;
		}
		/* Drop the remainder of the marker line and re-emit it after the
		   injected array so the surrounding statement stays valid. */
		tail = hit + strlen(marker);
		*hit = '\0';
		fputs(line, out);
		fputs("\n  ", out);
		write_metrics_json(out);
		fputs(tail, out);
		replaced = 1;
	}
	fclose(in);
	fclose(out);
	if (!replaced) {
		fprintf(stderr, "template %s has no %s marker\n",
				cfg.template_path, marker);
		return -1;
	}
	printf("wrote %s\n", out_path);
	return 0;
}

/* ------------------------------------------------------------------ config */

static void apply_defaults(void)
{
	static const long d_sizes[] = { 1000, 10000, 100000, 1000000 };
	static const long q_sizes[] = { 1000, 5000 };
	static const int d_pools[] = { 8, 16, 32, 64, 128, 256 };
	const long *src = cfg.quick ? q_sizes : d_sizes;
	int i;

	cfg.nsizes = cfg.quick ? (int)(sizeof(q_sizes) / sizeof(q_sizes[0]))
			: (int)(sizeof(d_sizes) / sizeof(d_sizes[0]));
	for (i = 0; i < cfg.nsizes; i++)
		cfg.sizes[i] = src[i];
	cfg.npool_sizes = (int)(sizeof(d_pools) / sizeof(d_pools[0]));
	for (i = 0; i < cfg.npool_sizes; i++)
		cfg.pool_sizes[i] = d_pools[i];
	cfg.workload_records = cfg.quick ? 20000 : 100000;
	cfg.workload_ops = cfg.quick ? 3000 : 20000;
	cfg.point_ops = cfg.quick ? 2000 : 20000;
	cfg.wal_records = cfg.quick ? 500 : 2000;
	cfg.pool = 64;
	cfg.fill_factor = 50;
	cfg.seed = 20261104ULL;
	snprintf(cfg.results_dir, sizeof(cfg.results_dir), "%s", "../results");
	snprintf(cfg.template_path, sizeof(cfg.template_path), "%s",
			"dashboard_template.html");
}

static void parse_sizes(const char *s)
{
	int got = 0;

	while (*s != '\0' && got < MAX_SIZES) {
		char *end;
		long v = strtol(s, &end, 10);

		if (end == s)
			break;
		cfg.sizes[got++] = v;
		s = (*end == ',') ? end + 1 : end;
	}
	if (got > 0)
		cfg.nsizes = got;
}

static void usage(const char *prog)
{
	printf("usage: %s [options]\n"
			"  --quick              small sizes and op counts (fast pass)\n"
			"  --sizes a,b,c        record counts for the scaling sweep\n"
			"  --pool N             buffer pool pages for the main phases\n"
			"  --fill F             B+ tree fill factor (50-90)\n"
			"  --ops N              operations per workload stream\n"
			"  --workload-records N indexed keys per workload\n"
			"  --out DIR            artifact directory (default ../results)\n"
			"  --template FILE      dashboard template\n"
			"  --keep               leave scratch index files in place\n"
			"  --seed N             rng seed\n"
			"Environment: TOYDB_RESULTS_DIR, TOYDB_DASHBOARD_TEMPLATE,\n"
			"             TOYDB_DEBUG=1 re-enables PF/AM tracing\n", prog);
}

static int need_value(const char *opt, int i, int argc)
{
	if (i >= argc) {
		fprintf(stderr, "missing value for %s\n", opt);
		return -1;
	}
	return 0;
}

static int parse_args(int argc, char **argv)
{
	int i;
	const char *v;
	const char *env;
	int quick = 0;

	/* apply_defaults() selects the size/op tables from cfg.quick, so --quick
	   must be known before the defaults are laid down. It also has to win over
	   the option loop below, which may reset values apply_defaults chose. */
	for (i = 1; i < argc; i++) {
		if (strcmp(argv[i], "--quick") == 0)
			quick = 1;
		else if (strcmp(argv[i], "--help") == 0
				|| strcmp(argv[i], "-h") == 0) {
			cfg.quick = quick;
			apply_defaults();
			usage(argv[0]);
			return 1;
		}
	}

	cfg.quick = quick;
	apply_defaults();

	for (i = 1; i < argc; i++) {
		v = argv[i];
		if (strcmp(v, "--keep") == 0) {
			cfg.keep_scratch = 1;
		} else if (strcmp(v, "--sizes") == 0) {
			if (need_value(v, i + 1, argc) != 0)
				return -1;
			parse_sizes(argv[++i]);
		} else if (strcmp(v, "--pool") == 0) {
			if (need_value(v, i + 1, argc) != 0)
				return -1;
			cfg.pool = atoi(argv[++i]);
			if (cfg.pool < 1 || cfg.pool > 1024) {
				fprintf(stderr, "pool size must be within 1-1024\n");
				return -1;
			}
		} else if (strcmp(v, "--fill") == 0) {
			if (need_value(v, i + 1, argc) != 0)
				return -1;
			cfg.fill_factor = atoi(argv[++i]);
			if (cfg.fill_factor < 50 || cfg.fill_factor > 90) {
				fprintf(stderr, "fill factor must be within 50-90\n");
				return -1;
			}
		} else if (strcmp(v, "--ops") == 0) {
			if (need_value(v, i + 1, argc) != 0)
				return -1;
			cfg.workload_ops = atol(argv[++i]);
		} else if (strcmp(v, "--workload-records") == 0) {
			if (need_value(v, i + 1, argc) != 0)
				return -1;
			cfg.workload_records = atol(argv[++i]);
		} else if (strcmp(v, "--out") == 0) {
			if (need_value(v, i + 1, argc) != 0)
				return -1;
			snprintf(cfg.results_dir, sizeof(cfg.results_dir), "%s",
					argv[++i]);
		} else if (strcmp(v, "--template") == 0) {
			if (need_value(v, i + 1, argc) != 0)
				return -1;
			snprintf(cfg.template_path, sizeof(cfg.template_path), "%s",
					argv[++i]);
		} else if (strcmp(v, "--seed") == 0) {
			if (need_value(v, i + 1, argc) != 0)
				return -1;
			cfg.seed = strtoull(argv[++i], NULL, 10);
		} else if (strcmp(v, "--quick") == 0) {
			/* already folded into apply_defaults() */
		} else {
			fprintf(stderr, "unknown option %s\n", v);
			usage(argv[0]);
			return -1;
		}
	}

	env = getenv("TOYDB_RESULTS_DIR");
	if (env != NULL && *env != '\0')
		snprintf(cfg.results_dir, sizeof(cfg.results_dir), "%s", env);
	env = getenv("TOYDB_DASHBOARD_TEMPLATE");
	if (env != NULL && *env != '\0')
		snprintf(cfg.template_path, sizeof(cfg.template_path), "%s", env);

	cfg.point_ops = clamp_l(cfg.workload_ops, 2000, 20000);
	rng_state = cfg.seed;
	if (cfg.workload_records < 100 || cfg.workload_ops < 1
			|| cfg.nsizes < 1) {
		fprintf(stderr, "workload sizes must be positive\n");
		return -1;
	}
	return 0;
}

/* ------------------------------------------------------------------- main */

int main(int argc, char **argv)
{
	char path[600];
	char results_json[600];
	time_t now;
	struct tm *tm_now;
	char run_iso[64];
	int rc;

	rc = parse_args(argc, argv);
	if (rc != 0)
		return rc < 0 ? 1 : 0;

	ensure_dir(cfg.results_dir);
	snprintf(scratch_base, sizeof(scratch_base), "%s/scratch",
			cfg.results_dir);
	ensure_dir(scratch_base);

	now = time(NULL);
	tm_now = localtime(&now);
	strftime(run_iso, sizeof(run_iso), "%Y-%m-%dT%H:%M:%S", tm_now);

	printf("toyDB Phase 5 benchmark\n");
	printf("  artifacts : %s\n", cfg.results_dir);
	printf("  template  : %s\n", cfg.template_path);
	printf("  mode      : %s  pool=%d  fill=%d  workload_records=%ld\n",
			cfg.quick ? "quick" : "full", cfg.pool, cfg.fill_factor,
			cfg.workload_records);

	bench_scaling();
	bench_bufferpool();
	bench_fillfactor();
	run_workload("tpcc", gen_tpcc);
	run_workload("social", gen_social);
	run_workload("logging", gen_logging);
	bench_wal(0);
	bench_wal(1);

	snprintf(path, sizeof(path), "%s/benchmark_results.csv", cfg.results_dir);
	write_csv(path);
	snprintf(results_json, sizeof(results_json), "%s/benchmark_results.json",
			cfg.results_dir);
	write_json(results_json, run_iso);
	snprintf(path, sizeof(path), "%s/dashboard.html", cfg.results_dir);
	write_dashboard(path);

	if (!cfg.keep_scratch) {
		DIR *d = opendir(scratch_base);
		struct dirent *de;

		if (d != NULL) {
			while ((de = readdir(d)) != NULL) {
				char f[800];

				if (de->d_name[0] == '.')
					continue;
				snprintf(f, sizeof(f), "%s/%s", scratch_base,
						de->d_name);
				remove(f);
			}
			closedir(d);
			rmdir(scratch_base);
		}
	}

	printf("\n%d metrics recorded, %ld failed operations\n", nmetrics,
			total_errors);
	printf("dashboard: %s/dashboard.html\n", cfg.results_dir);
	return total_errors == 0 ? 0 : 2;
}
