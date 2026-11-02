#include "slotted.h"
#include <string.h>

void init_slotted_page(char *page_data)
{
	SlottedPageHeader *header = (SlottedPageHeader *)page_data;

	header->num_slots = 0;
	header->free_space_offset = PF_PAGE_SIZE;
}

int insert_record(char *page_data, const char *record, short record_length)
{
	SlottedPageHeader *header = (SlottedPageHeader *)page_data;
	int slot_array_end;
	int free_space;
	short slot_index;

	if (page_data == NULL || record == NULL || record_length <= 0)
		return -1;

	slot_array_end = (int)sizeof(SlottedPageHeader) +
			(int)header->num_slots * (int)sizeof(Slot);
	free_space = (int)header->free_space_offset - slot_array_end;

	if (free_space < (int)sizeof(Slot) + record_length)
		return -1;

	slot_index = header->num_slots;
	header->free_space_offset -= record_length;
	memcpy(page_data + header->free_space_offset, record, record_length);
	header->slots[slot_index].offset = header->free_space_offset;
	header->slots[slot_index].length = record_length;
	header->num_slots++;

	return slot_index;
}

int delete_record(char *page_data, short slot_index)
{
	SlottedPageHeader *header = (SlottedPageHeader *)page_data;

	if (page_data == NULL || slot_index < 0 ||
			slot_index >= header->num_slots)
		return -1;

	if (header->slots[slot_index].length == 0)
		return -1;

	header->slots[slot_index].length = 0;
	header->slots[slot_index].offset = 0;

	return 0;
}

int get_next_record(char *page_data, short current_slot, char **record_ptr,
		short *record_len)
{
	SlottedPageHeader *header;
	int slot_index;

	if (page_data == NULL || record_ptr == NULL || record_len == NULL)
		return -1;

	header = (SlottedPageHeader *)page_data;
	for (slot_index = (int)current_slot + 1;
			slot_index < header->num_slots; slot_index++){
		if (header->slots[slot_index].length > 0){
			*record_ptr = page_data + header->slots[slot_index].offset;
			*record_len = header->slots[slot_index].length;
			return slot_index;
		}
	}

	return -1;
}

float calculate_space_utilization(char *page_data)
{
	SlottedPageHeader *header;
	int used_space;
	int slot_index;

	if (page_data == NULL)
		return 0.0f;

	header = (SlottedPageHeader *)page_data;
	used_space = (int)sizeof(SlottedPageHeader) +
			(int)header->num_slots * (int)sizeof(Slot);

	for (slot_index = 0; slot_index < header->num_slots; slot_index++){
		if (header->slots[slot_index].length > 0)
			used_space += header->slots[slot_index].length;
	}

	return (float)used_space * 100.0f / (float)PF_PAGE_SIZE;
}

/* Phase 2: Compact page - defragment by moving all valid records to the end */
int compact_page(char *page_data)
{
	SlottedPageHeader *header;
	char *dest;
	int slot_index;
	int total_record_size = 0;

	if (page_data == NULL)
		return -1;

	header = (SlottedPageHeader *)page_data;

	/* Calculate total size of valid records */
	for (slot_index = 0; slot_index < header->num_slots; slot_index++) {
		if (header->slots[slot_index].length > 0) {
			total_record_size += header->slots[slot_index].length;
		}
	}

	/* Start packing from the end of the page */
	dest = page_data + PF_PAGE_SIZE;

	/* Move valid records to the end, maintaining slot order */
	for (slot_index = 0; slot_index < header->num_slots; slot_index++) {
		if (header->slots[slot_index].length > 0) {
			dest -= header->slots[slot_index].length;
			/* Move record if not already in the right place */
			if (dest != page_data + header->slots[slot_index].offset) {
				memmove(dest, page_data + header->slots[slot_index].offset,
					header->slots[slot_index].length);
			}
			header->slots[slot_index].offset = (short)(dest - page_data);
		}
	}

	/* Update free space offset */
	header->free_space_offset = (short)(dest - page_data);

	return 0;
}

/* Phase 2: Split page - move approximately half the records to a new page */
int split_page(char *src_page, char *dst_page, short *split_slot_index)
{
	SlottedPageHeader *src_header;
	SlottedPageHeader *dst_header;
	int num_valid = 0;
	int slot_index;
	int split_point;
	int moved = 0;
	char *dest;

	if (src_page == NULL || dst_page == NULL || split_slot_index == NULL)
		return -1;

	src_header = (SlottedPageHeader *)src_page;
	dst_header = (SlottedPageHeader *)dst_page;

	/* Count valid records */
	for (slot_index = 0; slot_index < src_header->num_slots; slot_index++) {
		if (src_header->slots[slot_index].length > 0)
			num_valid++;
	}

	if (num_valid < 2)
		return -1;  /* Not enough records to split */

	/* Split at midpoint of valid records */
	split_point = (num_valid + 1) / 2;

	/* Initialize destination page */
	init_slotted_page(dst_page);

	/* Start packing from the end of destination page */
	dest = dst_page + PF_PAGE_SIZE;

	/* Move the second half of valid records to the new page */
	for (slot_index = 0; slot_index < src_header->num_slots; slot_index++) {
		if (src_header->slots[slot_index].length > 0) {
			if (moved >= split_point) {
				/* Move this record to destination page */
				dest -= src_header->slots[slot_index].length;
				memmove(dest, src_page + src_header->slots[slot_index].offset,
					src_header->slots[slot_index].length);

				/* Add slot to destination page */
				dst_header->slots[dst_header->num_slots].offset =
					(short)(dest - dst_page);
				dst_header->slots[dst_header->num_slots].length =
					src_header->slots[slot_index].length;
				dst_header->num_slots++;

				/* Mark source slot as deleted (tombstone) */
				src_header->slots[slot_index].length = 0;
				src_header->slots[slot_index].offset = 0;
			} else {
				moved++;
			}
		}
	}

	dst_header->free_space_offset = (short)(dest - dst_page);
	*split_slot_index = (short)split_point;

	/* Compact the source page to reclaim space */
	compact_page(src_page);

	return 0;
}

/* Phase 2: Update record - update in place if same size, otherwise delete and reinsert */
int update_record(char *page_data, short slot_index, const char *new_record, short new_length)
{
	SlottedPageHeader *header;
	short old_length;
	short old_offset;
	int free_space;
	int slot_array_end;

	if (page_data == NULL || new_record == NULL || new_length <= 0)
		return -1;

	header = (SlottedPageHeader *)page_data;

	if (slot_index < 0 || slot_index >= header->num_slots)
		return -1;

	old_length = header->slots[slot_index].length;
	old_offset = header->slots[slot_index].offset;

	if (old_length <= 0)
		return -1;  /* Slot is deleted */

	if (new_length == old_length) {
		/* Same size - update in place */
		memcpy(page_data + old_offset, new_record, new_length);
		return 0;
	}

	if (new_length < old_length) {
		/* New record is smaller - update in place and adjust free space */
		memcpy(page_data + old_offset, new_record, new_length);
		header->slots[slot_index].length = new_length;
		/* Free space increases by the difference */
		header->free_space_offset += (old_length - new_length);
		return 0;
	}

	/* New record is larger - need to check if there's enough space */
	slot_array_end = (int)sizeof(SlottedPageHeader) +
			(int)header->num_slots * (int)sizeof(Slot);
	free_space = (int)header->free_space_offset - slot_array_end;

	/* We need additional (new_length - old_length) bytes */
	if (free_space >= (new_length - old_length)) {
		/* Enough space - shift records if needed and update */
		/* First try to compact to make room at the end */
		compact_page(page_data);

		/* Recalculate free space after compaction */
		slot_array_end = (int)sizeof(SlottedPageHeader) +
				(int)header->num_slots * (int)sizeof(Slot);
		free_space = (int)header->free_space_offset - slot_array_end;

		if (free_space >= (new_length - old_length)) {
			/* Update in place after compaction made room */
			memcpy(page_data + old_offset, new_record, new_length);
			header->slots[slot_index].length = new_length;
			return 0;
		}
	}

	/* Not enough space - delete old record and try to insert new one */
	header->slots[slot_index].length = 0;
	header->slots[slot_index].offset = 0;

	/* Try to insert the new record */
	return insert_record(page_data, new_record, new_length);
}
