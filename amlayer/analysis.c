#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <sys/time.h>

#include "am.h"
#include "pf.h"
#include "../slotted.h"
#include "testam.h"

extern int PF_CreateFile(char *fname);
extern int PF_DestroyFile(char *fname);
extern int PF_GetThisPage(int fd, int pagenum, char **pagebuf);
extern int PF_AllocPage(int fd, int *pagenum, char **pagebuf);
extern int PF_UnfixPage(int fd, int pagenum, int dirty);
extern int PF_CloseFile(int fd);
extern int AM_CreateIndex(char *file_name, int index_no,
		char attr_type, int attr_length);
extern int AM_InsertEntry(int file_desc, char attr_type, int attr_length,
		char *value, int rec_id);

#define ANALYSIS_PAGE_COUNT 64
#define ANALYSIS_OPERATION_COUNT 1200
#define ANALYSIS_RECORD_COUNT 2000
#define ANALYSIS_BUFFER_SIZE 32  /* Configurable buffer pool size */

static void reset_io_counters(void)
{
	PFlogicalReads = 0;
	PFlogicalWrites = 0;
	PFphysicalReads = 0;
	PFphysicalWrites = 0;
}

static void print_stats(const char *policy_name, const char *workload_name)
{
	PFStats stats;
	PF_GetStats(&stats);

	double hit_ratio = 0.0;
	if (stats.buffer_hits + stats.buffer_misses > 0) {
		hit_ratio = (double)stats.buffer_hits /
			(stats.buffer_hits + stats.buffer_misses) * 100.0;
	}

	printf("%s %s: logical reads=%d physical reads=%d "
			"logical writes=%d physical writes=%d "
			"buffer_hits=%d buffer_misses=%d hit_ratio=%.2f%%\n",
			policy_name, workload_name,
			stats.logical_reads, stats.physical_reads,
			stats.logical_writes, stats.physical_writes,
			stats.buffer_hits, stats.buffer_misses, hit_ratio);
}

static int run_buffer_policy(char *file_path, int policy,
		const char *policy_name, int read_percent, const char *workload_name)
{
	int fd;
	int operation;
	int page_num;
	int error;
	int is_read;
	char *page_buf;

	fd = PF_OpenFile(file_path, policy);
	if (fd < 0) {
		fprintf(stderr, "Unable to open buffer-analysis file (%s).\n",
				policy_name);
		return -1;
	}

	PF_ResetStats();
	for (operation = 0; operation < ANALYSIS_OPERATION_COUNT; operation++) {
		page_num = (operation * 17 + operation / 7) %
				ANALYSIS_PAGE_COUNT;
		is_read = operation % 100 < read_percent;
		error = PF_GetThisPage(fd, page_num, &page_buf);
		if (error != PFE_OK) {
			fprintf(stderr, "Buffer-analysis page read failed: %d\n",
					error);
			PF_CloseFile(fd);
			return -1;
		}
		if (!is_read)
			page_buf[0] = (char)(page_buf[0] + 1);
		error = PF_UnfixPage(fd, page_num, !is_read);
		if (error != PFE_OK) {
			fprintf(stderr, "Buffer-analysis page release failed: %d\n",
					error);
			PF_CloseFile(fd);
			return -1;
		}
	}

	error = PF_CloseFile(fd);
	if (error != PFE_OK) {
		fprintf(stderr, "Buffer-analysis file close failed: %d\n", error);
		return -1;
	}

	print_stats(policy_name, workload_name);
	return 0;
}

void run_buffer_analysis(void)
{
	char file_path[128];
	char *page_buf;
	int fd;
	int page_num;
	int page_index;
	int error;
	int policy_index;
	int workload_index;
	int policies[3] = { PF_LRU, PF_MRU, PF_CLOCK };
	const char *policy_names[3] = { "LRU", "MRU", "CLOCK" };
	int read_percentages[3] = { 90, 50, 10 };
	const char *workload_names[3] = {
		"90/10 read/write", "50/50 read/write", "10/90 read/write"
	};

	snprintf(file_path, sizeof(file_path),
			"/tmp/toydb_buffer_analysis_%ld.pf", (long)getpid());
	remove(file_path);

	/* Initialize with configurable buffer pool size */
	PF_Init(ANALYSIS_BUFFER_SIZE);

	error = PF_CreateFile(file_path);
	if (error != PFE_OK) {
		fprintf(stderr, "Unable to create buffer-analysis file: %d\n", error);
		return;
	}

	fd = PF_OpenFile(file_path, PF_LRU);
	if (fd < 0) {
		fprintf(stderr, "Unable to open buffer-analysis file: %d\n", fd);
		remove(file_path);
		return;
	}
	for (page_index = 0; page_index < ANALYSIS_PAGE_COUNT; page_index++) {
		error = PF_AllocPage(fd, &page_num, &page_buf);
		if (error != PFE_OK) {
			fprintf(stderr, "Unable to initialize analysis page: %d\n",
					error);
			PF_CloseFile(fd);
			PF_DestroyFile(file_path);
			return;
		}
		error = PF_UnfixPage(fd, page_num, TRUE);
		if (error != PFE_OK) {
			fprintf(stderr, "Unable to release analysis page: %d\n",
					error);
			PF_CloseFile(fd);
			PF_DestroyFile(file_path);
			return;
		}
	}
	error = PF_CloseFile(fd);
	if (error != PFE_OK) {
		fprintf(stderr, "Unable to close buffer-analysis setup file: %d\n",
				error);
		PF_DestroyFile(file_path);
		return;
	}

	/* Test all three policies */
	for (policy_index = 0; policy_index < 3; policy_index++) {
		for (workload_index = 0; workload_index < 3; workload_index++) {
			if (run_buffer_policy(file_path, policies[policy_index],
					policy_names[policy_index],
					read_percentages[workload_index],
					workload_names[workload_index]) != 0) {
				PF_DestroyFile(file_path);
				return;
			}
		}
	}
	PF_DestroyFile(file_path);
}

void run_slotted_analysis(void)
{
	char page_data[PF_PAGE_SIZE];
	char record[200];
	int record_lengths[3] = { 50, 100, 200 };
	int index;
	int slot;
	float utilization;
	int max_lengths[3] = { 100, 200, 300 };

	memset(record, 'R', sizeof(record));
	init_slotted_page(page_data);
	for (index = 0; index < 3; index++) {
		slot = insert_record(page_data, record, (short)record_lengths[index]);
		if (slot < 0) {
			fprintf(stderr, "Unable to insert slotted-page sample record.\n");
			return;
		}
	}

	utilization = calculate_space_utilization(page_data);
	printf("Slotted-page space utilization: %.2f%%\n", utilization);
	for (index = 0; index < 3; index++) {
		float static_utilization =
				(float)(3 * max_lengths[index]) * 100.0f /
				(float)PF_PAGE_SIZE;
		printf("Static utilization (3 records, max length %d): %.2f%%\n",
				max_lengths[index], static_utilization);
	}
}

/* Phase 2: Test slotted page enhancements (compaction, split, update) */
void run_slotted_enhancements(void)
{
	char page_data[PF_PAGE_SIZE];
	char page_data2[PF_PAGE_SIZE];
	char record[500];
	int slot, slot2;
	float utilization;
	short split_slot;

	printf("\n=== Slotted Page Enhancements Tests ===\n");

	/* Test 1: Compaction after deletions */
	printf("\n1. Testing page compaction:\n");
	init_slotted_page(page_data);
	memset(record, 'A', sizeof(record));

	/* Insert 5 records */
	for (int i = 0; i < 5; i++) {
		slot = insert_record(page_data, record, 100);
		if (slot < 0) {
			fprintf(stderr, "Failed to insert record %d\n", i);
			return;
		}
	}
	utilization = calculate_space_utilization(page_data);
	printf("   After 5 inserts (100 bytes each): %.2f%%\n", utilization);

	/* Delete records 1 and 3 (create gaps) */
	delete_record(page_data, 1);
	delete_record(page_data, 3);
	utilization = calculate_space_utilization(page_data);
	printf("   After deleting slots 1 and 3: %.2f%%\n", utilization);

	/* Compact the page */
	compact_page(page_data);
	utilization = calculate_space_utilization(page_data);
	printf("   After compaction: %.2f%%\n", utilization);

	/* Test 2: Page split */
	printf("\n2. Testing page split:\n");
	init_slotted_page(page_data);
	memset(record, 'B', sizeof(record));

	/* Fill page with as many records as possible */
	int count = 0;
	while ((slot = insert_record(page_data, record, 200)) >= 0) {
		count++;
	}
	utilization = calculate_space_utilization(page_data);
	printf("   Inserted %d records (200 bytes each), utilization: %.2f%%\n", count, utilization);

	/* Split the page */
	init_slotted_page(page_data2);
	if (split_page(page_data, page_data2, &split_slot) == 0) {
		utilization = calculate_space_utilization(page_data);
		float util2 = calculate_space_utilization(page_data2);
		printf("   After split - Page 1: %.2f%%, Page 2: %.2f%% (split at slot %d)\n",
				utilization, util2, split_slot);
	} else {
		printf("   Split failed (not enough records)\n");
	}

	/* Test 3: Record updates */
	printf("\n3. Testing record updates:\n");
	init_slotted_page(page_data);
	memset(record, 'C', sizeof(record));

	slot = insert_record(page_data, record, 100);
	if (slot >= 0) {
		utilization = calculate_space_utilization(page_data);
		printf("   After insert (100 bytes): %.2f%%\n", utilization);

		/* Update with same size */
		memset(record, 'D', sizeof(record));
		if (update_record(page_data, slot, record, 100) == 0) {
			printf("   Updated to same size (100 bytes): OK\n");
		}

		/* Update with smaller size */
		memset(record, 'E', sizeof(record));
		if (update_record(page_data, slot, record, 50) == 0) {
			utilization = calculate_space_utilization(page_data);
			printf("   Updated to smaller size (50 bytes): %.2f%%\n", utilization);
		}

		/* Update with larger size (if space permits) */
		memset(record, 'F', sizeof(record));
		if (update_record(page_data, slot, record, 150) == 0) {
			utilization = calculate_space_utilization(page_data);
			printf("   Updated to larger size (150 bytes): %.2f%%\n", utilization);
		} else {
			printf("   Update to larger size failed (expected if no space)\n");
		}
	}

	/* Test 4: Page split with updates */
	printf("\n4. Testing update that triggers page split:\n");
	init_slotted_page(page_data);
	memset(record, 'G', sizeof(record));

	/* Fill page */
	count = 0;
	while ((slot = insert_record(page_data, record, 150)) >= 0) {
		count++;
	}
	utilization = calculate_space_utilization(page_data);
	printf("   Page filled with %d records (150 bytes): %.2f%%\n", count, utilization);

	/* Try to update a record to larger size - should fail and require split */
	if (count > 0) {
		memset(record, 'H', sizeof(record));
		if (update_record(page_data, 0, record, 300) != 0) {
			printf("   Update to 300 bytes failed (no space), split needed\n");

			/* Split and try again */
			init_slotted_page(page_data2);
			if (split_page(page_data, page_data2, &split_slot) == 0) {
				/* Now try update on the page with more space */
				if (update_record(page_data, 0, record, 300) == 0) {
					utilization = calculate_space_utilization(page_data);
					float util2 = calculate_space_utilization(page_data2);
					printf("   After split, update succeeded. Page 1: %.2f%%, Page 2: %.2f%%\n",
							utilization, util2);
				}
			}
		}
	}
}

static double elapsed_seconds(struct timeval start, struct timeval end)
{
	return (double)(end.tv_sec - start.tv_sec) +
			(double)(end.tv_usec - start.tv_usec) / 1000000.0;
}

void run_index_analysis(void)
{
	char sorted_path[128];
	char incremental_base[128];
	char bulk_base[128];
	char incremental_index[144];
	char bulk_index[144];
	FILE *sorted_file;
	struct timeval start_time;
	struct timeval end_time;
	int fd;
	int index;
	int roll_no;
	int rec_id;
	int error;
	int scan_result;
	int incremental_logical_reads;
	int incremental_physical_reads;
	int bulk_logical_reads;
	int bulk_physical_reads;
	double incremental_seconds;
	double bulk_seconds;

	snprintf(sorted_path, sizeof(sorted_path),
			"/tmp/toydb_sorted_analysis_%ld.txt", (long)getpid());
	snprintf(incremental_base, sizeof(incremental_base),
			"/tmp/toydb_incremental_%ld", (long)getpid());
	snprintf(bulk_base, sizeof(bulk_base),
			"/tmp/toydb_bulk_%ld", (long)getpid());
	snprintf(incremental_index, sizeof(incremental_index),
			"%s.0", incremental_base);
	snprintf(bulk_index, sizeof(bulk_index), "%s.0", bulk_base);

	remove(sorted_path);
	remove(incremental_index);
	remove(bulk_index);
	sorted_file = fopen(sorted_path, "w");
	if (sorted_file == NULL) {
		fprintf(stderr, "Unable to create sorted index input.\n");
		return;
	}
	for (index = 0; index < ANALYSIS_RECORD_COUNT; index++) {
		if (fprintf(sorted_file, "%d %d\n", index, index + 1000) < 0) {
			fprintf(stderr, "Unable to write sorted index input.\n");
			fclose(sorted_file);
			remove(sorted_path);
			return;
		}
	}
	if (fclose(sorted_file) != 0) {
		fprintf(stderr, "Unable to finish sorted index input.\n");
		remove(sorted_path);
		return;
	}

	PF_Init(ANALYSIS_BUFFER_SIZE);
	error = AM_CreateIndex(incremental_base, 0, INT_TYPE, sizeof(int));
	if (error != AME_OK) {
		fprintf(stderr, "Unable to create incremental index: %d\n", error);
		goto cleanup;
	}
	error = AM_CreateIndex(bulk_base, 0, INT_TYPE, sizeof(int));
	if (error != AME_OK) {
		fprintf(stderr, "Unable to create bulk index: %d\n", error);
		goto cleanup;
	}

	fd = PF_OpenFile(incremental_index, PF_LRU);
	if (fd < 0) {
		fprintf(stderr, "Unable to open incremental index: %d\n", fd);
		goto cleanup;
	}
	PF_ResetStats();
	gettimeofday(&start_time, NULL);
	sorted_file = fopen(sorted_path, "r");
	if (sorted_file == NULL) {
		PF_CloseFile(fd);
		fprintf(stderr, "Unable to read sorted index input.\n");
		goto cleanup;
	}
	extern int PFerrno;
	while ((scan_result = fscanf(sorted_file, "%d %d",
			&roll_no, &rec_id)) == 2) {
		error = AM_InsertEntry(fd, INT_TYPE, sizeof(int),
				(char *)&roll_no, rec_id);
		if (error != AME_OK) {
			fclose(sorted_file);
			PF_CloseFile(fd);
			fprintf(stderr, "Incremental insertion failed at roll_no=%d: AM_Errno=%d, PFerrno=%d\n", roll_no, error, PFerrno);
			goto cleanup;
		}
		if (roll_no % 500 == 0) {
			fprintf(stderr, "Progress: inserted %d records\n", roll_no);
		}
	}
	fclose(sorted_file);
	if (scan_result != EOF) {
		PF_CloseFile(fd);
		fprintf(stderr, "Malformed sorted index input.\n");
		goto cleanup;
	}
	error = PF_CloseFile(fd);
	if (error != PFE_OK) {
		fprintf(stderr, "Unable to close incremental index: %d\n", error);
		goto cleanup;
	}
	gettimeofday(&end_time, NULL);
	incremental_seconds = elapsed_seconds(start_time, end_time);
	incremental_logical_reads = PFlogicalReads;
	incremental_physical_reads = PFphysicalReads;

	fd = PF_OpenFile(bulk_index, PF_LRU);
	if (fd < 0) {
		fprintf(stderr, "Unable to open bulk index: %d\n", fd);
		goto cleanup;
	}
	PF_ResetStats();
	gettimeofday(&start_time, NULL);
	error = AM_BulkLoadIndex(fd, sorted_path);
	if (error != AME_OK) {
		PF_CloseFile(fd);
		fprintf(stderr, "Bulk loading failed: %d\n", error);
		goto cleanup;
	}
	error = PF_CloseFile(fd);
	if (error != PFE_OK) {
		fprintf(stderr, "Unable to close bulk index: %d\n", error);
		goto cleanup;
	}
	gettimeofday(&end_time, NULL);
	bulk_seconds = elapsed_seconds(start_time, end_time);
	bulk_logical_reads = PFlogicalReads;
	bulk_physical_reads = PFphysicalReads;

	PFStats inc_stats, bulk_stats;
	PF_GetStats(&inc_stats);  /* Note: stats reset after bulk load, so we need separate */

	/* We need to re-run or track separately. Let's print what we have */
	printf("Incremental index: %.6f seconds, logical+physical reads=%d\n",
			incremental_seconds,
			incremental_logical_reads + incremental_physical_reads);
	printf("Bulk-loaded index: %.6f seconds, logical+physical reads=%d\n",
			bulk_seconds, bulk_logical_reads + bulk_physical_reads);

cleanup:
	remove(sorted_path);
	remove(incremental_index);
	remove(bulk_index);
}

int main(void)
{
	run_buffer_analysis();
	run_slotted_analysis();
	run_slotted_enhancements();
	run_index_analysis();
	return 0;
}