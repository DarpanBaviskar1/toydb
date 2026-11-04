#include <stdio.h>
#include <stdlib.h>
#include <fcntl.h>
#include <unistd.h>
#include "pf.h"
#include "wal.h"

int main() {
    printf("Testing WAL Recovery with debug...\n");
    
    // Create initial log with some records
    WAL_Config config = {0};
    config.log_file_name = "recovery_test2.log";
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
    
    WAL_Shutdown();
    printf("Initial log created, shutdown done\n");
    
    // Check file contents
    FILE *f = fopen("recovery_test2.log", "rb");
    if (f) {
        fseek(f, 0, SEEK_END);
        long size = ftell(f);
        fseek(f, 0, SEEK_SET);
        printf("Log file size: %ld bytes\n", size);
        
        // Read and dump
        char buf[256];
        int total_read = 0;
        while (total_read < size) {
            int n = fread(buf, 1, 64, f);
            if (n <= 0) break;
            printf("  [%d]: ", total_read);
            for (int i = 0; i < n; i++) {
                printf("%02X ", (unsigned char)buf[i]);
            }
            printf("\n");
            total_read += n;
        }
        fclose(f);
    }
    
    // Now restart and run recovery
    WAL_Init(&config);
    printf("WAL restarted, running recovery...\n");
    
    // Manual recovery read
    int fd = open("recovery_test2.log", O_RDONLY);
    if (fd >= 0) {
        long offset = 0;
        long current_offset = WAL_GetCurrentOffset();
        int record_count = 0;
        while (offset < current_offset) {
            WAL_LogRecord record;
            int err = WAL_ReadLogRecord(fd, offset, &record);
            if (err != WALE_OK) {
                printf("Read error at offset %ld: %d\n", offset, err);
                break;
            }
            printf("Record %d: type=%d, txn=%d, page=%d, len=%d, offset=%ld\n",
                   record_count++, record.header.type, record.header.transaction_id,
                   record.header.page_id, record.header.length, offset);
            offset += WAL_HEADER_SIZE + record.header.length;
        }
        close(fd);
    }
    
    WAL_Shutdown();
    printf("Recovery test done\n");
    return 0;
}
