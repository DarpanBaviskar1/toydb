/* wal.h: Write-Ahead Logging interface */
#ifndef WAL_H
#define WAL_H

#include "pf.h"

/* WAL error codes */
#define WALE_OK           0
#define WALE_NOMEM       -1
#define WALE_UNIX        -2
#define WALE_INVALIDLSN  -3
#define WALE_LOG_FULL    -4
#define WALE_NOTINIT     -5

/* Log record types */
#define WAL_INSERT       1
#define WAL_DELETE       2
#define WAL_UPDATE       3
#define WAL_NEWPAGE      4
#define WAL_FREEPAGE     5
#define WAL_CHECKPOINT   6
#define WAL_COMMIT       7
#define WAL_ABORT        8
#define WAL_PAGE_MODIFY  9

/* Maximum log record size. Must hold a full page image: PF_UnfixPage logs the
   whole modified page, and a smaller cap makes every page record fail the
   length check and leave the log empty. */
#define WAL_MAX_RECORD_SIZE PF_PAGE_SIZE

/* Log Sequence Number (LSN) */
typedef struct {
    int file_id;      /* log file identifier */
    long offset;      /* byte offset in log file */
} LSN;

/* Log record header - in-memory version (may have padding) */
typedef struct WAL_LogRecordHeader {
    short type;           /* log record type */
    int   transaction_id; /* transaction ID */
    LSN   prev_lsn;       /* previous LSN for this transaction */
    LSN   undo_lsn;       /* LSN to undo (for compensation records) */
    int   page_id;        /* page ID (fd << 16 | pagenum) */
    int   length;         /* length of data following header */
    unsigned int checksum; /* CRC32 checksum of the record */
} WAL_LogRecordHeader;

/* Packed on-disk header format (no padding) */
typedef struct __attribute__((packed)) WAL_LogRecordHeaderPacked {
    short type;           /* log record type */
    int   transaction_id; /* transaction ID */
    int   prev_file_id;   /* previous LSN file_id */
    long  prev_offset;    /* previous LSN offset */
    int   undo_file_id;   /* undo LSN file_id */
    long  undo_offset;    /* undo LSN offset */
    int   page_id;        /* page ID (fd << 16 | pagenum) */
    int   length;         /* length of data following header */
    unsigned int checksum; /* CRC32 checksum of the record */
} WAL_LogRecordHeaderPacked;

#define WAL_HEADER_SIZE sizeof(WAL_LogRecordHeaderPacked)

/* Full log record */
typedef struct WAL_LogRecord {
    WAL_LogRecordHeader header;
    char data[WAL_MAX_RECORD_SIZE];
} WAL_LogRecord;

/* WAL statistics */
typedef struct WAL_Stats {
    int total_records;
    int total_bytes;
    int flushes;
    int checkpoints;
    int active_transactions;
} WAL_Stats;

/* WAL configuration */
typedef struct WAL_Config {
    char *log_file_name;      /* name of log file */
    int max_log_size;         /* maximum log file size (bytes) */
    int flush_interval;       /* flush interval in records */
    int enable_checksums;     /* enable CRC32 checksums */
} WAL_Config;

/* WAL interface functions */
extern int WAL_Init(WAL_Config *config);
extern int WAL_Shutdown();
extern int WAL_WriteLogRecord(int type, int transaction_id, int page_id,
                         char *data, int length, LSN prev_lsn, LSN undo_lsn,
                         LSN *out_lsn);
extern int WAL_ForceFlush(LSN lsn);
extern int WAL_Checkpoint();
extern int WAL_Recovery(int (*redo_fn)(WAL_LogRecord *),
                        int (*undo_fn)(WAL_LogRecord *));
extern void WAL_GetStats(WAL_Stats *stats);
extern int WAL_BeginTransaction(int transaction_id);
extern int WAL_CommitTransaction(int transaction_id);
extern int WAL_AbortTransaction(int transaction_id);

/* Log reading functions */
extern long WAL_GetCurrentOffset();
extern int WAL_ReadLogRecord(int fd, long offset, WAL_LogRecord *record);

/* MVCC interface */
typedef struct MVCC_Version {
    int transaction_id;       /* creating transaction ID */
    int begin_ts;             /* begin timestamp */
    int end_ts;               /* end timestamp (0 if active) */
    char *data;               /* version data */
    int data_length;          /* length of data */
    struct MVCC_Version *next; /* next version in chain */
} MVCC_Version;

extern int MVCC_Init();
extern int MVCC_CreateVersion(int page_id, int slot, int transaction_id,
                              char *data, int length);
extern MVCC_Version *MVCC_GetVisibleVersion(int page_id, int slot,
                                            int transaction_id, int timestamp);
extern int MVCC_GarbageCollect(int oldest_active_timestamp);
extern void MVCC_Cleanup();

/* Checksum functions */
extern unsigned int CRC32_Compute(char *data, int length);
extern int CRC32_Verify(char *data, int length, unsigned int expected);

#endif /* WAL_H */