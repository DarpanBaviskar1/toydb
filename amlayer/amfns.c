# include <stdio.h>
# include <stdlib.h>
# include <string.h>
# include "pf.h"
# include "am.h"

extern int AM_InsertintoLeaf();

/* Phase 3: B+ tree configuration globals */
short AM_FillFactor = 50;         /* default fill factor 50% */
short AM_PrefixCompression = 1;   /* default enable prefix compression */
short AM_CoveringIndex = 0;       /* default disable covering index */


/* Creates a secondary idex file called fileName.indexNo */
AM_CreateIndex(fileName,indexNo,attrType,attrLength)
char *fileName;/* Name of indexed file */
int indexNo;/*number of this index for file */
char attrType;/* 'c' for char ,'i' for int ,'f' for float */
int attrLength; /* 4 for 'i' or 'f', 1-255 for 'c' */
{
	return AM_CreateIndexWithOptions(fileName, indexNo, attrType, attrLength, 0,
			AM_FillFactor, AM_PrefixCompression, AM_CoveringIndex);
}


/* Phase 3: Create index with custom options (fill factor, prefix compression, covering index) */
AM_CreateIndexWithOptions(fileName, indexNo, attrType, attrLength, includeLength,
		fillFactor, prefixCompression, coveringIndex)
char *fileName;
int indexNo;
char attrType;
int attrLength;
int includeLength;      /* length of included (non-key) columns for covering index */
short fillFactor;       /* fill factor percentage (50-90) */
short prefixCompression; /* enable prefix compression (0/1) */
short coveringIndex;     /* enable covering index (0/1) */
{
	char *pageBuf;
	char indexfName[AM_MAX_FNAME_LENGTH];
	int pageNum;
	int fileDesc;
	int errVal;
	int maxKeys;
	AM_LEAFHEADER head, *header;

	/* Check the parameters */
	if ((attrType != 'c') && (attrType != 'f') && (attrType != 'i'))
	{
		AM_Errno = AME_INVALIDATTRTYPE;
		return(AME_INVALIDATTRTYPE);
	}

	if ((attrLength < 1) || (attrLength > 255))
	{
		AM_Errno = AME_INVALIDATTRLENGTH;
		return(AME_INVALIDATTRLENGTH);
	}

	if (attrLength != 4)
		if (attrType !='c')
		{
			AM_Errno = AME_INVALIDATTRLENGTH;
			return(AME_INVALIDATTRLENGTH);
		}

	if (includeLength < 0 || includeLength > 255)
	{
		AM_Errno = AME_INVALIDATTRLENGTH;
		return(AME_INVALIDATTRLENGTH);
	}

	if (fillFactor < 50 || fillFactor > 90)
		fillFactor = 50;  /* default to 50% */

	header = &head;

	/* Get the filename with extension and create a paged file by that name*/
	sprintf(indexfName,"%s.%d",fileName,indexNo);
	errVal = PF_CreateFile(indexfName);
	AM_Check;

	/* open the new file */
	fileDesc = PF_OpenFile(indexfName, PF_LRU);
	if (fileDesc < 0)
	{
		AM_Errno = AME_PF;
		return(AME_PF);
	}

	/* allocate a new page for the root */
	errVal = PF_AllocPage(fileDesc,&pageNum,&pageBuf);
	AM_Check;

	/* initialise the header */
	header->pageType = 'l';
	header->nextLeafPage = AM_NULL_PAGE;
	header->recIdPtr = PF_PAGE_SIZE;
	header->keyPtr = AM_sl;
	header->freeListPtr = AM_NULL;
	header->numinfreeList = 0;
	header->attrLength = attrLength;
	header->numKeys = 0;
	header->includeLength = includeLength;
	header->fillFactor = fillFactor;

	/* Phase 3: Calculate maxKeys with fill factor */
	/* maxKeys is the maximum number of keys that can fit in a page */
	maxKeys = (PF_PAGE_SIZE - AM_sint - AM_si) / (AM_si + attrLength);
	/* Apply fill factor - reduce maxKeys so that split happens at fillFactor% */
	/* For example, if fillFactor=70, we want split at 70% capacity */
	/* So effective maxKeys = maxKeys * fillFactor / 100 */
	header->maxKeys = (maxKeys * fillFactor) / 100;

	/* Make maxKeys even for simpler split logic */
	if ((header->maxKeys % 2) != 0)
		header->maxKeys = header->maxKeys - 1;

	/* Ensure minimum of 2 keys per page */
	if (header->maxKeys < 2)
		header->maxKeys = 2;

	/* copy the header onto the page */
	bcopy(header,pageBuf,AM_sl);

	errVal = PF_UnfixPage(fileDesc,pageNum,TRUE);
	AM_Check;

	/* Close the file */
	errVal = PF_CloseFile(fileDesc);
	AM_Check;

	/* initialise the root page and the leftmost page numbers */
	AM_RootPageNum = pageNum;
	return(AME_OK);
}


/* Destroys the index fileName.indexNo */
AM_DestroyIndex(fileName,indexNo)
char *fileName;/* name of indexed file */
int indexNo; /* number of this index for file */

{
	char indexfName[AM_MAX_FNAME_LENGTH];
	int errVal;

	sprintf(indexfName,"%s.%d",fileName,indexNo);
	errVal = PF_DestroyFile(indexfName);
	AM_Check;
	return(AME_OK);
}


/* Deletes the recId from the list for value and deletes value if list
becomes empty */
AM_DeleteEntry(fileDesc,attrType,attrLength,value,recId)
int fileDesc; /* file Descriptor */
char attrType; /* 'c' , 'i' or 'f' */
int attrLength; /* 4 for 'i' or 'f' , 1-255 for 'c' */
char *value;/* Value of key whose corr recId is to be deleted */
int recId; /* id of the record to delete */

{
	char *pageBuf;/* buffer to hold the page */
	int pageNum; /* page Number of the page in buffer */
	int index;/* index where key is present */
	int status; /* whether key is in tree or not */
	short nextRec;/* contains the next record on the list */
	short oldhead; /* contains the old head of the list */
	short temp; 
	char *currRecPtr;/* pointer to the current record in the list */
	AM_LEAFHEADER head,*header;/* header of the page */
	int recSize; /* length of key,ptr pair for a leaf */
	int tempRec; /* holds the recId of the current record */
	int errVal; /* holds the return value of functions called within 
				                            this function */
	int i; /* loop index */


	/* check the parameters */
	if ((attrType != 'c') && (attrType != 'f') && (attrType != 'i'))
		{
		 AM_Errno = AME_INVALIDATTRTYPE;
		 return(AME_INVALIDATTRTYPE);
                }

	if (value == NULL) 
		{
		 AM_Errno = AME_INVALIDVALUE;
		 return(AME_INVALIDVALUE);
                }

	if (fileDesc < 0) 
		{
		 AM_Errno = AME_FD;
		 return(AME_FD);
                }

	/* initialise the header */
	header = &head;
	
	/* find the pagenumber and the index of the key to be deleted if it is
	there */
	status = AM_Search(fileDesc,attrType,attrLength,value,&pageNum,
			   &pageBuf,&index);
	
	/* check if return value is an error */
	if (status < 0) 
		{
		 AM_Errno = status;
		 return(status);
                }
	
	/* The key is not in the tree */
	if (status == AM_NOT_FOUND) 
		{
		 /* AM_Search leaves the leaf fixed for the caller, so every early
		    return has to release it. An abandoned fix keeps the page in the
		    pool, and PF_CloseFile later refuses to close the whole file. */
		errVal = PF_UnfixPage(fileDesc,pageNum,FALSE);
		if (errVal != PFE_OK)
			{
			 AM_Errno = AME_PF;
			 return(AME_PF);
	                }
		 AM_Errno = AME_NOTFOUND;
		 return(AME_NOTFOUND);
                }
	
	bcopy(pageBuf,header,AM_sl);
	recSize = attrLength + AM_ss;
	currRecPtr = pageBuf + AM_sl + (index - 1)*recSize + attrLength;
	bcopy(currRecPtr,&nextRec,AM_ss);
	
	/* search the list for recId */
	while(nextRec != 0)
	{
		bcopy(pageBuf + nextRec,&tempRec,AM_si);
		
		/* found the recId to be deleted */
		if (recId == tempRec)
		{
			/* Delete recId */
			bcopy(pageBuf + nextRec + AM_si,currRecPtr,AM_ss);
			header->numinfreeList++;
			oldhead = header->freeListPtr;
			header->freeListPtr = nextRec;
			bcopy(&oldhead,pageBuf + nextRec + AM_si,AM_ss);
			break;
		}
		else 
	        {
			/* go over to the next item on the list */
			currRecPtr = pageBuf + nextRec + AM_si;
			bcopy(currRecPtr,&nextRec,AM_ss);
		}
	}
	
	/* if end of list reached then key not in tree */
	if (nextRec == AM_NULL)
		{
		 /* the leaf was left untouched, but it is still fixed */
		errVal = PF_UnfixPage(fileDesc,pageNum,FALSE);
		if (errVal != PFE_OK)
			{
			 AM_Errno = AME_PF;
			 return(AME_PF);
	                }
		 AM_Errno = AME_NOTFOUND;
		 return(AME_NOTFOUND);
                }
	
	/* check if list is empty */
	bcopy(pageBuf + AM_sl + (index - 1)*recSize + attrLength,&temp,AM_ss);
	if (temp == 0)
	{
		/* list is empty , so delete key from the list */
		for(i = index; i < (header->numKeys);i++)
			bcopy(pageBuf + AM_sl + i*recSize,pageBuf + AM_sl + 
				(i-1)*recSize,recSize);
		header->numKeys--;
		header->keyPtr = header->keyPtr - recSize;
	}
	
	/* copy the header onto the buffer */
	bcopy(header,pageBuf,AM_sl);
	
	errVal = PF_UnfixPage(fileDesc,pageNum,TRUE);
	
	/* empty the stack so that it is set for next amlayer call */
	AM_EmptyStack();
	  {
	   AM_Errno = AME_OK;
	   return(AME_OK);
          }
}








/* Inserts a value,recId pair into the tree */
AM_InsertEntry(fileDesc,attrType,attrLength,value,recId)
int fileDesc; /* file Descriptor */
char attrType; /* 'i' or 'c' or 'f' */
int attrLength; /* 4 for 'i' or 'f', 1-255 for 'c' */
char *value; /* value to be inserted */ 
int recId; /* recId to be inserted */

{
	char *pageBuf; /* buffer to hold page */
	int pageNum; /* page number of the page in buffer */
	int index; /* index where key can be found or can be inserted */
	int status; /* whether key is old or new */
	int inserted; /* Whether key has been inserted into the leaf or 
	                      splitting is needed */
	int addtoparent; /* Whether key has to be added to the parent */ 
	int errVal; /* return value of functions within this function */
	char key[AM_MAXATTRLENGTH]; /* holds the attribute to be passed 
						  back to the parent */

	
	/* check the parameters */
	if ((attrType != 'c') && (attrType != 'f') && (attrType != 'i'))
		{
		 AM_Errno = AME_INVALIDATTRTYPE;
		 return(AME_INVALIDATTRTYPE);
                }

	if (value == NULL) 
		{
		 AM_Errno = AME_INVALIDVALUE;
		 return(AME_INVALIDVALUE);
                }

	if (fileDesc < 0) 
		{
		 AM_Errno = AME_FD;
		 return(AME_FD);
                }
	
	
	/* Search the leaf for the key */
	status = AM_Search(fileDesc,attrType,attrLength,value,&pageNum,
			   &pageBuf,&index);


	
	/* check if there is an error */
	if (status < 0) 
	{ 
		AM_EmptyStack();
		AM_Errno = status;
		return(status);
	}
	
	/* Insert into leaf the key,recId pair */
	inserted = AM_InsertintoLeaf(pageBuf,attrLength,value,recId,index,
				     status);

	/* if key has been inserted then done */
	if (inserted == TRUE)
	{
		errVal = PF_UnfixPage(fileDesc,pageNum,TRUE);
		AM_Check;
		AM_TRACE("AM_InsertEntry: inserted TRUE, emptying stack\n");
		AM_EmptyStack();
		return(AME_OK);
	}
	
	/* check if there is any error */
	if (inserted < 0) 
	{
		AM_EmptyStack();
		AM_Errno = inserted;
		return(inserted);
	}
	
	/* if not inserted then have to split */
	if (inserted == FALSE)
	{
		/* Split the leaf page */
		addtoparent = AM_SplitLeaf(fileDesc,pageBuf,&pageNum,
			     attrLength,recId,value, status,index,key);
		
		/* check for errors */
		if (addtoparent < 0) 
		{
			AM_EmptyStack();
			{
			 AM_Errno = addtoparent;
			 return(addtoparent);
                        }
		}
		
		/* if key has to be added to the parent */
		if (addtoparent == TRUE)
		{
			AM_TRACE("AM_InsertEntry: calling AM_AddtoParent, stack ptr=%d\n", AM_topofStackPtr);
			errVal = AM_AddtoParent(fileDesc,pageNum,key,attrLength);
			if (errVal < 0)
			{
				AM_EmptyStack();
				AM_Errno = errVal;
				return(errVal);
			}
		}
	}
	AM_EmptyStack();
	return(AME_OK);
}

#define BULK_VEC_START 1024

/* One (separator key, child page) pair per node of the level currently being
   built.  Sized by bulk_vec_cap and grown on demand so bulk loading is not
   capped by a compile-time page count; a parent level is always narrower than
   the level below it, so one capacity covers all four buffers. */
static int *separators;
static int *child_pages;
static int *next_separators;
static int *next_child_pages;
static int bulk_vec_cap;

static int AM_BulkVecEnsure(int cap)
{
	int *p;

	if (bulk_vec_cap >= cap)
		return TRUE;

	p = (int *)realloc(separators, cap * sizeof(int));
	if (p == NULL)
		return FALSE;
	separators = p;
	p = (int *)realloc(child_pages, cap * sizeof(int));
	if (p == NULL)
		return FALSE;
	child_pages = p;
	p = (int *)realloc(next_separators, cap * sizeof(int));
	if (p == NULL)
		return FALSE;
	next_separators = p;
	p = (int *)realloc(next_child_pages, cap * sizeof(int));
	if (p == NULL)
		return FALSE;
	next_child_pages = p;

	bulk_vec_cap = cap;
	return TRUE;
}

/* Builds a sorted integer-key index by packing leaves and parents directly. */
int AM_BulkLoadIndex(index_fd,sorted_file_path)
int index_fd;
char *sorted_file_path;
{
	FILE *input;
	char *page_buf;
	char *new_page_buf;
	char *old_first_buf;
	char *root_buf;
	char *first_buf;
	AM_LEAFHEADER *leaf;
	AM_INTHEADER *int_header;
	int page_num;
	int new_page_num;
	int first_page_num;
	int root_page_num;
	int roll_no;
	int rec_id;
	int previous_roll_no;
	int have_previous;
	int scan_result;
	int inserted;
	int err_val;
	int max_keys;
	int attr_length;
	int leaf_count;
	int level_count;
	int parent_count;
	int max_children;
	int base_children;
	int extra_children;
	int children_here;
	int parent_index;
	int child_index;
	int start;
	int key_offset;
	int leftmost_leaf_page_num;

	if (index_fd < 0) {
		AM_Errno = AME_FD;
		return AME_FD;
	}
	if (sorted_file_path == NULL) {
		AM_Errno = AME_INVALIDVALUE;
		return AME_INVALIDVALUE;
	}
	/* Start with a level vector that covers small files without reallocating;
	   the leaf pass below doubles it whenever it runs out. */
	if (AM_BulkVecEnsure(BULK_VEC_START) == FALSE) {
		AM_Errno = AME_INTERROR;
		return AME_INTERROR;
	}

	input = fopen(sorted_file_path, "r");
	if (input == NULL) {
		AM_Errno = AME_INTERROR;
		return AME_INTERROR;
	}

	err_val = PF_GetFirstPage(index_fd, &page_num, &page_buf);
	if (err_val != PFE_OK) {
		fclose(input);
		AM_Errno = AME_PF;
		return AME_PF;
	}

	first_page_num = page_num;
	leaf = (AM_LEAFHEADER *)page_buf;
	attr_length = leaf->attrLength;
	/* Get fill factor from the header */
	short fill_factor = leaf->fillFactor;
	if (fill_factor < 50 || fill_factor > 90)
		fill_factor = 50;
	if (leaf->pageType != 'l' || leaf->numKeys != 0 ||
			attr_length != sizeof(int)) {
		PF_UnfixPage(index_fd, page_num, FALSE);
		fclose(input);
		AM_Errno = AME_INVALIDATTRLENGTH;
		return AME_INVALIDATTRLENGTH;
	}

	/* Calculate max_keys with fill factor */
	max_keys = (PF_PAGE_SIZE - AM_sint - AM_si) /
			(AM_si + attr_length);
	/* Apply fill factor */
	max_keys = (max_keys * fill_factor) / 100;
	if (max_keys % 2 != 0)
		max_keys--;
	if (max_keys < 2)
		max_keys = 2;

	memset(page_buf, 0, PF_PAGE_SIZE);
	leaf = (AM_LEAFHEADER *)page_buf;
	leaf->pageType = 'l';
	leaf->nextLeafPage = AM_NULL_PAGE;
	leaf->recIdPtr = PF_PAGE_SIZE;
	leaf->keyPtr = AM_sl;
	leaf->freeListPtr = AM_NULL;
	leaf->numinfreeList = 0;
	leaf->attrLength = attr_length;
	leaf->numKeys = 0;
	leaf->maxKeys = max_keys;
	leaf->fillFactor = fill_factor;

	leaf_count = 1;
	child_pages[0] = first_page_num;
	separators[0] = 0;
	previous_roll_no = 0;
	have_previous = FALSE;

	while ((scan_result = fscanf(input, "%d %d", &roll_no, &rec_id)) == 2) {
		if (have_previous && roll_no <= previous_roll_no) {
			PF_UnfixPage(index_fd, page_num, TRUE);
			fclose(input);
			AM_Errno = AME_INVALIDVALUE;
			return AME_INVALIDVALUE;
		}

		leaf = (AM_LEAFHEADER *)page_buf;
		inserted = AM_InsertintoLeaf(page_buf, attr_length,
				(char *)&roll_no, rec_id, leaf->numKeys + 1,
				AM_NOT_FOUND);
		if (inserted < 0) {
			PF_UnfixPage(index_fd, page_num, TRUE);
			fclose(input);
			AM_Errno = inserted;
			return inserted;
		}
		if (inserted == TRUE) {
			previous_roll_no = roll_no;
			have_previous = TRUE;
			continue;
		}

		if (leaf_count >= bulk_vec_cap) {
			/* The next leaf needs a slot in this level's vector. */
			if (AM_BulkVecEnsure(bulk_vec_cap * 2) == FALSE) {
				PF_UnfixPage(index_fd, page_num, TRUE);
				fclose(input);
				AM_Errno = AME_INTERROR;
				return AME_INTERROR;
			}
		}

		err_val = PF_AllocPage(index_fd, &new_page_num, &new_page_buf);
		if (err_val != PFE_OK) {
			PF_UnfixPage(index_fd, page_num, TRUE);
			fclose(input);
			AM_Errno = AME_PF;
			return AME_PF;
		}

		leaf = (AM_LEAFHEADER *)page_buf;
		leaf->nextLeafPage = new_page_num;
		err_val = PF_UnfixPage(index_fd, page_num, TRUE);
		if (err_val != PFE_OK) {
			PF_UnfixPage(index_fd, new_page_num, FALSE);
			fclose(input);
			AM_Errno = AME_PF;
			return AME_PF;
		}

		page_num = new_page_num;
		page_buf = new_page_buf;
		memset(page_buf, 0, PF_PAGE_SIZE);
		leaf = (AM_LEAFHEADER *)page_buf;
		leaf->pageType = 'l';
		leaf->nextLeafPage = AM_NULL_PAGE;
		leaf->recIdPtr = PF_PAGE_SIZE;
		leaf->keyPtr = AM_sl;
		leaf->freeListPtr = AM_NULL;
		leaf->numinfreeList = 0;
		leaf->attrLength = attr_length;
		leaf->numKeys = 0;
		leaf->maxKeys = max_keys;
		leaf->fillFactor = fill_factor;

		separators[leaf_count] = roll_no;
		child_pages[leaf_count] = new_page_num;
		leaf_count++;

		inserted = AM_InsertintoLeaf(page_buf, attr_length,
				(char *)&roll_no, rec_id, 1, AM_NOT_FOUND);
		if (inserted != TRUE) {
			PF_UnfixPage(index_fd, page_num, TRUE);
			fclose(input);
			AM_Errno = AME_INTERROR;
			return AME_INTERROR;
		}
		previous_roll_no = roll_no;
		have_previous = TRUE;
	}

	if (scan_result != EOF || ferror(input)) {
		PF_UnfixPage(index_fd, page_num, TRUE);
		fclose(input);
		AM_Errno = AME_INVALIDVALUE;
		return AME_INVALIDVALUE;
	}
	if (fclose(input) != 0) {
		PF_UnfixPage(index_fd, page_num, TRUE);
		AM_Errno = AME_INTERROR;
		return AME_INTERROR;
	}

	err_val = PF_UnfixPage(index_fd, page_num, TRUE);
	if (err_val != PFE_OK) {
		AM_Errno = AME_PF;
		return AME_PF;
	}

	leftmost_leaf_page_num = first_page_num;
	if (leaf_count > 1) {
		/* Move the first leaf aside so page zero can hold the final root. */
		err_val = PF_GetThisPage(index_fd, first_page_num, &old_first_buf);
		if (err_val != PFE_OK) {
			AM_Errno = AME_PF;
			return AME_PF;
		}
		err_val = PF_AllocPage(index_fd, &new_page_num, &new_page_buf);
		if (err_val != PFE_OK) {
			PF_UnfixPage(index_fd, first_page_num, FALSE);
			AM_Errno = AME_PF;
			return AME_PF;
		}
		memcpy(new_page_buf, old_first_buf, PF_PAGE_SIZE);
		err_val = PF_UnfixPage(index_fd, new_page_num, TRUE);
		if (err_val != PFE_OK) {
			PF_UnfixPage(index_fd, first_page_num, FALSE);
			AM_Errno = AME_PF;
			return AME_PF;
		}
		err_val = PF_UnfixPage(index_fd, first_page_num, FALSE);
		if (err_val != PFE_OK) {
			AM_Errno = AME_PF;
			return AME_PF;
		}
		child_pages[0] = new_page_num;
		leftmost_leaf_page_num = new_page_num;
	}

	level_count = leaf_count;
	max_children = max_keys + 1;
	while (level_count > 1) {
		parent_count = (level_count + max_children - 1) / max_children;
		base_children = level_count / parent_count;
		extra_children = level_count % parent_count;
		start = 0;

		for (parent_index = 0; parent_index < parent_count;
				parent_index++) {
			children_here = base_children;
			if (parent_index < extra_children)
				children_here++;

			err_val = PF_AllocPage(index_fd, &root_page_num, &root_buf);
			if (err_val != PFE_OK) {
				AM_Errno = AME_PF;
				return AME_PF;
			}

			memset(root_buf, 0, PF_PAGE_SIZE);
			int_header = (AM_INTHEADER *)root_buf;
			int_header->pageType = 'i';
			int_header->numKeys = children_here - 1;
			int_header->maxKeys = max_keys;
			int_header->attrLength = attr_length;
			int_header->fillFactor = fill_factor;

			bcopy((char *)&child_pages[start], root_buf + AM_sint, AM_si);
			for (child_index = 1; child_index < children_here;
					child_index++) {
				int level_child = start + child_index;
				key_offset = AM_sint + AM_si +
						(child_index - 1) * (attr_length + AM_si);
				bcopy((char *)&separators[level_child],
						root_buf + key_offset, attr_length);
				bcopy((char *)&child_pages[level_child],
						root_buf + key_offset + attr_length, AM_si);
			}

			err_val = PF_UnfixPage(index_fd, root_page_num, TRUE);
			if (err_val != PFE_OK) {
				AM_Errno = AME_PF;
				return AME_PF;
			}

			next_child_pages[parent_index] = root_page_num;
			next_separators[parent_index] =
					start == 0 ? 0 : separators[start];
			start += children_here;
		}

		for (parent_index = 0; parent_index < parent_count;
				parent_index++) {
			child_pages[parent_index] = next_child_pages[parent_index];
			separators[parent_index] = next_separators[parent_index];
		}
		level_count = parent_count;
	}

	root_page_num = child_pages[0];
	if (root_page_num != first_page_num) {
		err_val = PF_GetThisPage(index_fd, root_page_num, &root_buf);
		if (err_val != PFE_OK) {
			AM_Errno = AME_PF;
			return AME_PF;
		}
		err_val = PF_GetThisPage(index_fd, first_page_num, &first_buf);
		if (err_val != PFE_OK) {
			PF_UnfixPage(index_fd, root_page_num, FALSE);
			AM_Errno = AME_PF;
			return AME_PF;
		}

		memcpy(first_buf, root_buf, PF_PAGE_SIZE);
		err_val = PF_UnfixPage(index_fd, first_page_num, TRUE);
		if (err_val != PFE_OK) {
			PF_UnfixPage(index_fd, root_page_num, FALSE);
			AM_Errno = AME_PF;
			return AME_PF;
		}
		err_val = PF_UnfixPage(index_fd, root_page_num, FALSE);
		if (err_val != PFE_OK) {
			AM_Errno = AME_PF;
			return AME_PF;
		}
	}

	AM_RootPageNum = first_page_num;
	AM_LeftPageNum = leftmost_leaf_page_num;
	AM_Errno = AME_OK;
	return AME_OK;
}


/* error messages */
static char *AMerrormsg[] = {
"No error",
"Invalid Attribute Length",
"Key Not Found in Tree",
"PF error",
"Internal error - contact database manager immediately",
"Invalid scan Descriptor",
"Invalid operator to OpenIndexScan",
"Scan Over",
"Scan Table is full",
"Invalid Attribute Type",
"Invalid file Descriptor",
"Invalid value to Delete or Insert Entry"
};


AM_PrintError(s)
char *s;

{
   fprintf(stderr,"%s",s);
   fprintf(stderr,"%s",AMerrormsg[-1*AM_Errno]);
   if (AM_Errno == AME_PF)
      /* print the PF error message */
      PF_PrintError(" ");
   else 
     fprintf(stderr,"\n");
}
