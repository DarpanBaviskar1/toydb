#include <stdio.h>
#include <stdlib.h>
#include "pf.h"
#include "wal.h"

int redo_count = 0;
int undo_count = 0;

int my_redo(WAL_LogRecord *record) {
    printf("REDO: type=%d, txn=%d, page=%d, len=%d\n", 
           record->header.type, record->header.transaction_id, 
           record->header.page_id, record->header.length);
    redo_count++;
    return WALE_OK;
}

int my_undo(WAL_LogRecord *record) {
    printf("UNDO: type=%d, txn=%d, page=%d, len=%d\n", 
           record->header.type, record->header.transaction_id, 
           record->header.page_id, record->header.length);
    undo_count++;
    return WALE_OK;
}

int main() {
    printf("Testing WAL Recovery...\n");
    
    // Create initial log with some records
    WAL_Config config = {0};
    config.log_file_name = "recovery_test.log";
    config.max_log_size = 1024 * 1024;
    config.flush_interval = 5;
    config.enable_checksums = 1;
    
    int err = WAL_Init(&config);
    if (err != WALE_OK) {
        printf("WAL_Init failed: %d\n", err);
        return 1;
    }
    
    // Transaction 1: committed
    int txn1 = WAL_BeginTransaction(200);
    WAL_WriteLogRecord(WAL_INSERT, txn1, 0x00010001, "data1", 5, (LSN){-1,-1}, (LSN){-1,-1}, NULL);
    WAL_WriteLogRecord(WAL_UPDATE, txn1, 0x00010002, "data2", 5, (LSN){-1,-1}, (LSN){-1,-1}, NULL);
    WAL_CommitTransaction(txn1);
    
    // Transaction 2: committed
    int txn2 = WAL_BeginTransaction(201);
    WAL_WriteLogRecord(WAL_INSERT, txn2, 0x00010003, "data3", 5, (LSN){-1,-1}, (LSN){-1,-1}, NULL);
    WAL_CommitTransaction(txn2);
    
    // Transaction 3: NOT committed (will be rolled back on recovery)
    int txn3 = WAL_BeginTransaction(202);
    WAL_WriteLogRecord(WAL_INSERT, txn3, 0x00010004, "data4", 5, (LSN){-1,-1}, (LSN){-1,-1}, NULL);
    WAL_WriteLogRecord(WAL_UPDATE, txn3, 0x00010005, "data5", 5, (LSN){-1,-1}, (LSN){-1,-1}, NULL);
    // No commit - this transaction should be undone
    
    WAL_Shutdown();
    printf("Initial log created, shutdown done\n");
    
    // Now restart and run recovery
    WAL_Init(&config);
    printf("WAL restarted, running recovery...\n");
    
    err = WAL_Recovery(my_redo, my_undo);
    if (err != WALE_OK) {
        printf("Recovery failed: %d\n", err);
        return 1;
    }
    
    printf("Recovery complete: %d redo, %d undo\n", redo_count, undo_count);
    
    WAL_Shutdown();
    printf("Recovery test PASSED\n");
    return 0;
}
