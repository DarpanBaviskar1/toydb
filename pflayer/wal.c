/* wal.c: Write-Ahead Logging implementation */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/types.h>
#include <sys/stat.h>
#include "wal.h"

/* CRC32 table for checksums */
static unsigned int crc32_table[256];
static int crc32_table_init = 0;

/* WAL state */
static int wal_fd = -1;
static char *wal_log_file = NULL;
static long wal_current_offset = 0;
static int wal_record_count = 0;
static int wal_flush_interval = 10;
static int wal_enable_checksums = 1;
static int wal_max_log_size = 100 * 1024 * 1024; /* 100MB default */
static int wal_initialized = 0;
static int wal_next_transaction_id = 1;

/* Active transactions */
#define MAX_TRANSACTIONS 1024
static int active_transactions[MAX_TRANSACTIONS];
static LSN transaction_last_lsn[MAX_TRANSACTIONS];
static int num_active_transactions = 0;

/* MVCC version chains */
#define MAX_VERSION_CHAINS 10000
static MVCC_Version *version_chains[MAX_VERSION_CHAINS];
static int num_version_chains = 0;

/* Statistics */
static WAL_Stats wal_stats = {0};

/* Initialize CRC32 table */
static void CRC32_InitTable() {
    if (crc32_table_init) return;
    for (int i = 0; i < 256; i++) {
        unsigned int crc = i;
        for (int j = 0; j < 8; j++) {
            if (crc & 1)
                crc = (crc >> 1) ^ 0xEDB88320;
            else
                crc >>= 1;
        }
        crc32_table[i] = crc;
    }
    crc32_table_init = 1;
}

/* Compute CRC32 */
unsigned int CRC32_Compute(char *data, int length) {
    CRC32_InitTable();
    unsigned int crc = 0xFFFFFFFF;
    for (int i = 0; i < length; i++) {
        crc = (crc >> 8) ^ crc32_table[(crc ^ data[i]) & 0xFF];
    }
    return crc ^ 0xFFFFFFFF;
}

/* Verify CRC32 */
int CRC32_Verify(char *data, int length, unsigned int expected) {
    return CRC32_Compute(data, length) == expected;
}

/* Write log record to file */
static int WAL_WriteLogRecordInternal(WAL_LogRecord *record) {
    if (wal_fd < 0) return WALE_NOTINIT;

    int header_size = WAL_HEADER_SIZE;
    int total_size = header_size + record->header.length;

    /* Check if we need to rotate log file */
    if (wal_current_offset + total_size > wal_max_log_size) {
        /* For simplicity, just error - in production would rotate */
        return WALE_LOG_FULL;
    }

    /* Compute checksum if enabled - use packed header for consistency */
    if (wal_enable_checksums) {
        WAL_LogRecordHeaderPacked packed_header;
        packed_header.type = record->header.type;
        packed_header.transaction_id = record->header.transaction_id;
        packed_header.prev_file_id = record->header.prev_lsn.file_id;
        packed_header.prev_offset = record->header.prev_lsn.offset;
        packed_header.undo_file_id = record->header.undo_lsn.file_id;
        packed_header.undo_offset = record->header.undo_lsn.offset;
        packed_header.page_id = record->header.page_id;
        packed_header.length = record->header.length;
        packed_header.checksum = 0;  /* Zero for checksum computation */

        char checksum_buf[WAL_HEADER_SIZE + WAL_MAX_RECORD_SIZE];
        memcpy(checksum_buf, &packed_header, WAL_HEADER_SIZE);
        memcpy(checksum_buf + WAL_HEADER_SIZE, record->data, record->header.length);
        record->header.checksum = CRC32_Compute(checksum_buf,
            WAL_HEADER_SIZE + record->header.length - sizeof(unsigned int));
        packed_header.checksum = record->header.checksum;

        /* Write packed header and data */
        ssize_t written = write(wal_fd, &packed_header, WAL_HEADER_SIZE);
        if (written != WAL_HEADER_SIZE) {
            return WALE_UNIX;
        }
        written = write(wal_fd, record->data, record->header.length);
        if (written != record->header.length) {
            return WALE_UNIX;
        }
    } else {
        record->header.checksum = 0;

        WAL_LogRecordHeaderPacked packed_header;
        packed_header.type = record->header.type;
        packed_header.transaction_id = record->header.transaction_id;
        packed_header.prev_file_id = record->header.prev_lsn.file_id;
        packed_header.prev_offset = record->header.prev_lsn.offset;
        packed_header.undo_file_id = record->header.undo_lsn.file_id;
        packed_header.undo_offset = record->header.undo_lsn.offset;
        packed_header.page_id = record->header.page_id;
        packed_header.length = record->header.length;
        packed_header.checksum = 0;

        ssize_t written = write(wal_fd, &packed_header, WAL_HEADER_SIZE);
        if (written != WAL_HEADER_SIZE) {
            return WALE_UNIX;
        }
        written = write(wal_fd, record->data, record->header.length);
        if (written != record->header.length) {
            return WALE_UNIX;
        }
    }

    wal_current_offset += total_size;
    wal_record_count++;
    wal_stats.total_records++;
    wal_stats.total_bytes += total_size;

    /* Flush periodically */
    if (wal_record_count >= wal_flush_interval) {
        fsync(wal_fd);
        wal_record_count = 0;
        wal_stats.flushes++;
    }

    return WALE_OK;
}

/* Read log record from file */
int WAL_ReadLogRecord(int fd, long offset, WAL_LogRecord *record) {
    if (lseek(fd, offset, SEEK_SET) == -1) return WALE_UNIX;

    WAL_LogRecordHeaderPacked packed_header;
    ssize_t read_bytes = read(fd, &packed_header, WAL_HEADER_SIZE);
    if (read_bytes != WAL_HEADER_SIZE) return WALE_UNIX;

    if (packed_header.length > WAL_MAX_RECORD_SIZE) return WALE_INVALIDLSN;

    read_bytes = read(fd, record->data, packed_header.length);
    if (read_bytes != packed_header.length) return WALE_UNIX;

    /* Copy packed header to in-memory header */
    record->header.type = packed_header.type;
    record->header.transaction_id = packed_header.transaction_id;
    record->header.prev_lsn.file_id = packed_header.prev_file_id;
    record->header.prev_lsn.offset = packed_header.prev_offset;
    record->header.undo_lsn.file_id = packed_header.undo_file_id;
    record->header.undo_lsn.offset = packed_header.undo_offset;
    record->header.page_id = packed_header.page_id;
    record->header.length = packed_header.length;
    record->header.checksum = packed_header.checksum;

    /* Zero checksum field for verification computation */
    packed_header.checksum = 0;

    /* Verify checksum - compute on packed buffer (no struct padding) */
    if (wal_enable_checksums) {
        char checksum_buf[WAL_HEADER_SIZE + WAL_MAX_RECORD_SIZE];
        memcpy(checksum_buf, &packed_header, WAL_HEADER_SIZE);
        memcpy(checksum_buf + WAL_HEADER_SIZE, record->data, packed_header.length);
        unsigned int computed = CRC32_Compute(checksum_buf,
            WAL_HEADER_SIZE + packed_header.length - sizeof(unsigned int));
        PF_TRACE("WAL_ReadLogRecord: type=%d, txn=%d, page=%d, len=%d, stored=0x%08X, computed=0x%08X\n",
               record->header.type, record->header.transaction_id,
               record->header.page_id, record->header.length,
               record->header.checksum, computed);
        if (computed != record->header.checksum) {
            return WALE_INVALIDLSN;
        }
    }

    return WALE_OK;
}

int WAL_Init(WAL_Config *config) {
    if (wal_initialized) return WALE_OK;

    if (config) {
        wal_log_file = config->log_file_name ? strdup(config->log_file_name) : strdup("wal.log");
        wal_max_log_size = config->max_log_size > 0 ? config->max_log_size : 100 * 1024 * 1024;
        wal_flush_interval = config->flush_interval > 0 ? config->flush_interval : 10;
        wal_enable_checksums = config->enable_checksums;
    } else {
        wal_log_file = strdup("wal.log");
    }

    wal_fd = open(wal_log_file, O_CREAT | O_RDWR | O_APPEND, 0644);
    if (wal_fd < 0) {
        free(wal_log_file);
        return WALE_UNIX;
    }

    /* Get current file size */
    struct stat st;
    if (fstat(wal_fd, &st) == 0) {
        wal_current_offset = st.st_size;
    }

    CRC32_InitTable();
    wal_initialized = 1;
    wal_stats = (WAL_Stats){0};

    return WALE_OK;
}

int WAL_Shutdown() {
    if (!wal_initialized) return WALE_OK;

    /* Flush any pending records */
    if (wal_record_count > 0) {
        fsync(wal_fd);
        wal_stats.flushes++;
    }

    close(wal_fd);
    free(wal_log_file);
    wal_fd = -1;
    wal_log_file = NULL;
    wal_initialized = 0;

    /* Cleanup MVCC */
    MVCC_Cleanup();

    return WALE_OK;
}

int WAL_WriteLogRecord(int type, int transaction_id, int page_id,
                  char *data, int length, LSN prev_lsn, LSN undo_lsn,
                  LSN *out_lsn) {
    LSN result = {-1, -1};

    if (!wal_initialized) return WALE_NOTINIT;
    if (length > WAL_MAX_RECORD_SIZE) return WALE_INVALIDLSN;

    /* Find or assign transaction ID */
    if (transaction_id <= 0) {
        transaction_id = wal_next_transaction_id++;
    }

    /* Find previous LSN for this transaction */
    LSN actual_prev = {-1, -1};
    for (int i = 0; i < num_active_transactions; i++) {
        if (active_transactions[i] == transaction_id) {
            actual_prev = transaction_last_lsn[i];
            break;
        }
    }
    if (prev_lsn.file_id >= 0) actual_prev = prev_lsn;

    WAL_LogRecord record;
    record.header.type = type;
    record.header.transaction_id = transaction_id;
    record.header.prev_lsn = actual_prev;
    record.header.undo_lsn = undo_lsn;
    record.header.page_id = page_id;
    record.header.length = length;

    if (data && length > 0) {
        memcpy(record.data, data, length);
    }

    /* Write the record */
    long record_offset = wal_current_offset;
    int err = WAL_WriteLogRecordInternal(&record);
    if (err != WALE_OK) return err;

    /* Update transaction's last LSN */
    int found = 0;
    for (int i = 0; i < num_active_transactions; i++) {
        if (active_transactions[i] == transaction_id) {
            transaction_last_lsn[i] = (LSN){0, record_offset};
            found = 1;
            break;
        }
    }
    if (!found && num_active_transactions < MAX_TRANSACTIONS) {
        active_transactions[num_active_transactions] = transaction_id;
        transaction_last_lsn[num_active_transactions] = (LSN){0, record_offset};
        num_active_transactions++;
        wal_stats.active_transactions = num_active_transactions;
    }

    result = (LSN){0, record_offset};
    if (out_lsn) *out_lsn = result;
    return WALE_OK;
}

int WAL_ForceFlush(LSN lsn) {
    if (!wal_initialized) return WALE_NOTINIT;
    return fsync(wal_fd) == 0 ? WALE_OK : WALE_UNIX;
}

int WAL_Checkpoint() {
    if (!wal_initialized) return WALE_NOTINIT;

    /* Write checkpoint record */
    WAL_LogRecord record;
    record.header.type = WAL_CHECKPOINT;
    record.header.transaction_id = 0;
    record.header.prev_lsn = (LSN){-1, -1};
    record.header.undo_lsn = (LSN){-1, -1};
    record.header.page_id = -1;
    record.header.length = 0;

    int err = WAL_WriteLogRecordInternal(&record);
    if (err != WALE_OK) return err;

    /* Force flush to disk */
    fsync(wal_fd);
    wal_stats.checkpoints++;
    wal_stats.flushes++;

    return WALE_OK;
}

int WAL_Recovery(int (*redo_fn)(WAL_LogRecord *),
                 int (*undo_fn)(WAL_LogRecord *)) {
    if (!wal_initialized) return WALE_NOTINIT;

    if (wal_fd < 0) return WALE_OK;

    long offset = 0;
    WAL_LogRecord record;

    /* First pass: redo all committed transactions */
    while (offset < wal_current_offset) {
        int err = WAL_ReadLogRecord(wal_fd, offset, &record);
        if (err != WALE_OK) {
            break;
        }

        if (record.header.type == WAL_COMMIT) {
            if (redo_fn) redo_fn(&record);
        } else if (record.header.type != WAL_CHECKPOINT &&
                   record.header.type != WAL_ABORT) {
            if (redo_fn) redo_fn(&record);
        }

        offset += WAL_HEADER_SIZE + record.header.length;
    }

    /* Second pass: undo uncommitted transactions */
    /* This is simplified - in production would track transaction state */

    return WALE_OK;
}

void WAL_GetStats(WAL_Stats *stats) {
    *stats = wal_stats;
}

int WAL_BeginTransaction(int transaction_id) {
    if (!wal_initialized) return WALE_NOTINIT;
    if (transaction_id <= 0) transaction_id = wal_next_transaction_id++;

    if (num_active_transactions >= MAX_TRANSACTIONS) return WALE_NOMEM;

    active_transactions[num_active_transactions] = transaction_id;
    transaction_last_lsn[num_active_transactions] = (LSN){-1, -1};
    num_active_transactions++;
    wal_stats.active_transactions = num_active_transactions;

    return transaction_id;
}

int WAL_CommitTransaction(int transaction_id) {
    if (!wal_initialized) return WALE_NOTINIT;

    /* Find transaction */
    int idx = -1;
    for (int i = 0; i < num_active_transactions; i++) {
        if (active_transactions[i] == transaction_id) {
            idx = i;
            break;
        }
    }
    if (idx < 0) return WALE_INVALIDLSN;

    /* Write commit record */
    LSN commit_lsn;
    int err = WAL_WriteLogRecord(WAL_COMMIT, transaction_id, -1,
                                 NULL, 0,
                                 transaction_last_lsn[idx],
                                 (LSN){-1, -1},
                                 &commit_lsn);
    if (err != WALE_OK) return err;

    /* Force flush for durability */
    fsync(wal_fd);
    wal_stats.flushes++;

    /* Remove from active transactions */
    for (int i = idx; i < num_active_transactions - 1; i++) {
        active_transactions[i] = active_transactions[i + 1];
        transaction_last_lsn[i] = transaction_last_lsn[i + 1];
    }
    num_active_transactions--;
    wal_stats.active_transactions = num_active_transactions;

    return WALE_OK;
}

int WAL_AbortTransaction(int transaction_id) {
    if (!wal_initialized) return WALE_NOTINIT;

    /* Find transaction */
    int idx = -1;
    for (int i = 0; i < num_active_transactions; i++) {
        if (active_transactions[i] == transaction_id) {
            idx = i;
            break;
        }
    }
    if (idx < 0) return WALE_INVALIDLSN;

    /* Write abort record */
    LSN abort_lsn;
    int err = WAL_WriteLogRecord(WAL_ABORT, transaction_id, -1,
                                 NULL, 0,
                                 transaction_last_lsn[idx],
                                 (LSN){-1, -1},
                                 &abort_lsn);
    if (err != WALE_OK) return err;

    fsync(wal_fd);
    wal_stats.flushes++;

    /* Remove from active transactions */
    for (int i = idx; i < num_active_transactions - 1; i++) {
        active_transactions[i] = active_transactions[i + 1];
        transaction_last_lsn[i] = transaction_last_lsn[i + 1];
    }
    num_active_transactions--;
    wal_stats.active_transactions = num_active_transactions;

    return WALE_OK;
}

/* MVCC Implementation */

int MVCC_Init() {
    for (int i = 0; i < MAX_VERSION_CHAINS; i++) {
        version_chains[i] = NULL;
    }
    num_version_chains = 0;
    return WALE_OK;
}

int MVCC_CreateVersion(int page_id, int slot, int transaction_id,
                       char *data, int length) {
    int chain_idx = (page_id * 1000 + slot) % MAX_VERSION_CHAINS;

    MVCC_Version *version = (MVCC_Version *)malloc(sizeof(MVCC_Version));
    if (!version) return WALE_NOMEM;

    version->transaction_id = transaction_id;
    version->begin_ts = transaction_id; /* Simplified: use transaction ID as timestamp */
    version->end_ts = 0;
    version->data = (char *)malloc(length);
    if (!version->data) {
        free(version);
        return WALE_NOMEM;
    }
    memcpy(version->data, data, length);
    version->data_length = length;
    version->next = version_chains[chain_idx];
    version_chains[chain_idx] = version;

    return WALE_OK;
}

MVCC_Version *MVCC_GetVisibleVersion(int page_id, int slot,
                                     int transaction_id, int timestamp) {
    int chain_idx = (page_id * 1000 + slot) % MAX_VERSION_CHAINS;
    MVCC_Version *v = version_chains[chain_idx];

    while (v) {
        /* Check visibility: version created by committed transaction
         * with begin_ts <= timestamp and (end_ts == 0 || end_ts > timestamp) */
        if (v->begin_ts <= timestamp &&
            (v->end_ts == 0 || v->end_ts > timestamp)) {
            /* Check if this transaction created it or it's committed */
            if (v->transaction_id == transaction_id || v->end_ts > 0) {
                return v;
            }
        }
        v = v->next;
    }
    return NULL;
}

int MVCC_GarbageCollect(int oldest_active_timestamp) {
    int collected = 0;
    for (int i = 0; i < MAX_VERSION_CHAINS; i++) {
        MVCC_Version **prev = &version_chains[i];
        MVCC_Version *v = version_chains[i];

        while (v) {
            if (v->end_ts > 0 && v->end_ts < oldest_active_timestamp) {
                /* This version is no longer visible to any active transaction */
                MVCC_Version *to_free = v;
                *prev = v->next;
                v = v->next;
                free(to_free->data);
                free(to_free);
                collected++;
            } else {
                prev = &v->next;
                v = v->next;
            }
        }
    }
    return collected;
}

void MVCC_Cleanup() {
    for (int i = 0; i < MAX_VERSION_CHAINS; i++) {
        MVCC_Version *v = version_chains[i];
        while (v) {
            MVCC_Version *next = v->next;
            free(v->data);
            free(v);
            v = next;
        }
        version_chains[i] = NULL;
    }
    num_version_chains = 0;
}

/* Get current log offset */
long WAL_GetCurrentOffset() {
    return wal_current_offset;
}