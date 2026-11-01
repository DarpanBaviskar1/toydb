#ifndef SLOTTED_H
#define SLOTTED_H

#include "pflayer/pf.h"

typedef struct Slot {
	short offset;
	short length;
} Slot;

typedef struct SlottedPageHeader {
	short num_slots;
	short free_space_offset;
	Slot slots[];
} SlottedPageHeader;

void init_slotted_page(char *page_data);
int insert_record(char *page_data, const char *record, short record_length);
int delete_record(char *page_data, short slot_index);
int get_next_record(char *page_data, short current_slot, char **record_ptr,
		short *record_len);
float calculate_space_utilization(char *page_data);

/* Phase 2: Slotted page enhancements */
int compact_page(char *page_data);
int split_page(char *src_page, char *dst_page, short *split_slot_index);
int update_record(char *page_data, short slot_index, const char *new_record, short new_length);

#endif
