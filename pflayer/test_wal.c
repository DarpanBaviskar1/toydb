#include <stdio.h>
#include <stdlib.h>
#include "pf.h"
#include "wal.h"

int main() {
    printf("Testing WAL...\n");
    
    // Initialize PF layer
    PF_Init(64);
    
    // Enable WAL
    WAL_Config config = {0};
    config.log_file_name = "test_wal.log";
    config.max_log_size = 1024 * 1024;
    config.flush_interval = 5;
    config.enable_checksums = 1;
    
    int err = WAL_Init(&config);
    if (err != WALE_OK) {
        printf("WAL_Init failed: %d\n", err);
        return 1;
    }
    printf("WAL initialized\n");
    
    // Test transaction
    int txn = WAL_BeginTransaction(100);
    printf("Transaction started: %d\n", txn);
    
    // Log some records
    LSN lsn1, lsn2;
    err = WAL_WriteLogRecord(WAL_INSERT, txn, 0x00010001, "test data", 9, (LSN){-1,-1}, (LSN){-1,-1}, &lsn1);
    if (err != WALE_OK) {
        printf("Log INSERT failed: %d\n", err);
        return 1;
    }
    printf("Logged INSERT: lsn=%ld\n", lsn1.offset);
    
    err = WAL_WriteLogRecord(WAL_UPDATE, txn, 0x00010001, "updated", 7, (LSN){-1,-1}, (LSN){-1,-1}, &lsn2);
    if (err != WALE_OK) {
        printf("Log UPDATE failed: %d\n", err);
        return 1;
    }
    printf("Logged UPDATE: lsn=%ld\n", lsn2.offset);
    
    // Commit
    err = WAL_CommitTransaction(txn);
    if (err != WALE_OK) {
        printf("Commit failed: %d\n", err);
        return 1;
    }
    printf("Transaction committed\n");
    
    // Test checkpoint
    err = WAL_Checkpoint();
    if (err != WALE_OK) {
        printf("Checkpoint failed: %d\n", err);
        return 1;
    }
    printf("Checkpoint done\n");
    
    // Shutdown
    WAL_Shutdown();
    printf("WAL shutdown\n");
    
    // Verify log file exists
    FILE *f = fopen("test_wal.log", "r");
    if (f) {
        fseek(f, 0, SEEK_END);
        long size = ftell(f);
        fclose(f);
        printf("Log file size: %ld bytes\n", size);
    }
    
    printf("WAL test PASSED\n");
    return 0;
}
