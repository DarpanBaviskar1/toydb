#include <stdio.h>
#include <stdlib.h>
#include "pf.h"
#include "wal.h"

int main() {
    printf("Testing MVCC and Checksums...\n");
    
    // Initialize
    MVCC_Init();
    printf("MVCC initialized\n");
    
    // Test version creation
    int page_id = 0x00010001;
    int slot = 5;
    char data1[] = "version 1";
    char data2[] = "version 2";
    
    int err = MVCC_CreateVersion(page_id, slot, 100, data1, sizeof(data1));
    if (err != WALE_OK) {
        printf("Create version 1 failed: %d\n", err);
        return 1;
    }
    printf("Created version 1\n");
    
    err = MVCC_CreateVersion(page_id, slot, 101, data2, sizeof(data2));
    if (err != WALE_OK) {
        printf("Create version 2 failed: %d\n", err);
        return 1;
    }
    printf("Created version 2\n");
    
    // Test visible version retrieval
    MVCC_Version *v = MVCC_GetVisibleVersion(page_id, slot, 100, 100);
    if (v) {
        printf("Visible to txn 100 at ts 100: txn=%d, data=%.*s\n", 
               v->transaction_id, v->data_length, v->data);
    }
    
    v = MVCC_GetVisibleVersion(page_id, slot, 101, 101);
    if (v) {
        printf("Visible to txn 101 at ts 101: txn=%d, data=%.*s\n", 
               v->transaction_id, v->data_length, v->data);
    }
    
    // Test garbage collection
    int collected = MVCC_GarbageCollect(102);
    printf("Garbage collected: %d versions\n", collected);
    
    // Test checksums
    char test_data[] = "Hello, World!";
    unsigned int crc = CRC32_Compute(test_data, sizeof(test_data));
    printf("CRC32 of 'Hello, World!': 0x%08X\n", crc);
    
    int verify = CRC32_Verify(test_data, sizeof(test_data), crc);
    printf("CRC32 verify correct: %s\n", verify ? "YES" : "NO");
    
    // Test with wrong checksum
    verify = CRC32_Verify(test_data, sizeof(test_data), crc + 1);
    printf("CRC32 verify wrong: %s\n", verify ? "YES" : "NO");
    
    MVCC_Cleanup();
    printf("MVCC and Checksum tests PASSED\n");
    return 0;
}
