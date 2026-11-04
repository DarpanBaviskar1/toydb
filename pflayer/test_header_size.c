#include <stdio.h>
#include "wal.h"

int main() {
    printf("WAL_HEADER_SIZE = %zu\n", WAL_HEADER_SIZE);
    printf("sizeof(WAL_LogRecordHeaderPacked) = %zu\n", sizeof(WAL_LogRecordHeaderPacked));
    printf("sizeof(WAL_LogRecordHeader) = %zu\n", sizeof(WAL_LogRecordHeader));
    printf("sizeof(LSN) = %zu\n", sizeof(LSN));
    
    WAL_LogRecordHeaderPacked h;
    printf("Offset of type: %zu\n", (size_t)&h.type - (size_t)&h);
    printf("Offset of transaction_id: %zu\n", (size_t)&h.transaction_id - (size_t)&h);
    printf("Offset of prev_file_id: %zu\n", (size_t)&h.prev_file_id - (size_t)&h);
    printf("Offset of prev_offset: %zu\n", (size_t)&h.prev_offset - (size_t)&h);
    printf("Offset of undo_file_id: %zu\n", (size_t)&h.undo_file_id - (size_t)&h);
    printf("Offset of undo_offset: %zu\n", (size_t)&h.undo_offset - (size_t)&h);
    printf("Offset of page_id: %zu\n", (size_t)&h.page_id - (size_t)&h);
    printf("Offset of length: %zu\n", (size_t)&h.length - (size_t)&h);
    printf("Offset of checksum: %zu\n", (size_t)&h.checksum - (size_t)&h);
    return 0;
}
