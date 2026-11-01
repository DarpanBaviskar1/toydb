typedef struct am_leafheader
	{
		char pageType;
		int nextLeafPage;
		short recIdPtr;
		short keyPtr;
		short freeListPtr;
		short numinfreeList;
		short attrLength;
		short numKeys;
		short maxKeys;
		/* Phase 3: Covering index - include non-key columns */
		short includeLength;  /* total length of included columns */
		/* Phase 3: Fill factor */
		short fillFactor;     /* fill factor percentage (50-90) */
	}  AM_LEAFHEADER; /* Header for a leaf page */

typedef struct am_intheader
	{
		char pageType;
		short numKeys;
		short maxKeys;
		short attrLength;
		/* Phase 3: Prefix compression */
		short prefixLength;   /* length of common prefix stored separately */
		/* Phase 3: Fill factor */
		short fillFactor;     /* fill factor percentage (50-90) */
	}	AM_INTHEADER ; /* Header for an internal node */

extern int AM_RootPageNum; /* The page number of the root */
extern int AM_LeftPageNum; /* The page Number of the leftmost leaf */
extern int AM_Errno; /* last error in AM layer */
extern int AM_BulkLoadIndex(int index_fd, char *sorted_file_path);

/* Stack for B+ tree operations */
extern int AM_topofStackPtr;
extern void AM_PushStack(int pageNum, int offset);
extern void AM_PopStack(void);
extern void AM_topofStack(int *pageNum, int *offset);
extern void AM_EmptyStack(void);

/* Phase 3: B+ tree configuration */
extern short AM_FillFactor;      /* fill factor percentage (default 50) */
extern short AM_PrefixCompression; /* enable/disable prefix compression (default 1) */
extern short AM_CoveringIndex;     /* enable/disable covering index (default 0) */

/* Debug tracing, off unless TOYDB_DEBUG is set in the environment */
extern int AM_Verbose;
#define AM_TRACE(...) do { if (AM_Verbose) fprintf(stderr, __VA_ARGS__); } while (0)

extern int AM_CreateIndexWithOptions(char *fileName, int indexNo,
		char attrType, int attrLength, int includeLength,
		short fillFactor, short prefixCompression, short coveringIndex);

/* Phase 3: Prefix compression helper */
extern int AM_GetIntKey(char *pageBuf, AM_INTHEADER *header, int index, char *keyBuf);

# define AM_Check if (errVal != PFE_OK) {AM_Errno = AME_PF; return(AME_PF) ;}
# define AM_si sizeof(int)
# define AM_ss sizeof(short)
# define AM_sl sizeof(AM_LEAFHEADER)
# define AM_sint sizeof(AM_INTHEADER)
# define AM_sc sizeof(char)
# define AM_sf sizeof(float)
# define AM_NOT_FOUND 0 /* Key is not in tree */
# define AM_FOUND 1 /* Key is in tree */
# define AM_NULL 0 /* Null pointer for lists in a page */
# define AM_MAX_FNAME_LENGTH 80
# define AM_NULL_PAGE -1 
# define FREE 0 /* Free is chosen to be zero because C initialises all 
	   variablesto zero and we require that our scan table be initialised */
# define FIRST 1 
# define BUSY 2
# define LAST 3
# define OVER 4
# define ALL 0
# define EQUAL 1
# define LESS_THAN 2
# define GREATER_THAN 3
# define LESS_THAN_EQUAL 4
# define GREATER_THAN_EQUAL 5
# define NOT_EQUAL 6
# define MAXSCANS 20
# define AM_MAXATTRLENGTH 256


# define AME_OK 0
# define AME_INVALIDATTRLENGTH -1
# define AME_NOTFOUND -2
# define AME_PF -3
# define AME_INTERROR -4
# define AME_INVALID_SCANDESC -5
# define AME_INVALID_OP_TO_SCAN -6
# define AME_EOF -7
# define AME_SCAN_TAB_FULL -8
# define AME_INVALIDATTRTYPE -9
# define AME_FD -10
# define AME_INVALIDVALUE -11
