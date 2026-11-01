/* pf.h: externs and error codes for Paged File Interface*/
#ifndef PF_H
#define PF_H

#include <stdio.h>
#include <stdlib.h>

#ifndef TRUE
#define TRUE 1
#endif
#ifndef FALSE
#define FALSE 0
#endif

/************** Error Codes *********************************/
#define PFE_OK		0	/* OK */
#define PFE_NOMEM	-1	/* no memory */
#define PFE_NOBUF	-2	/* no buffer space */
#define PFE_PAGEFIXED 	-3	/* page already fixed in buffer */
#define PFE_PAGENOTINBUF -4	/* page to be unfixed is not in the buffer */
#define PFE_UNIX	-5	/* unix error */
#define PFE_INCOMPLETEREAD -6	/* incomplete read of page from file */
#define PFE_INCOMPLETEWRITE -7	/* incomplete write of page to file */
#define PFE_HDRREAD	-8	/* incomplete read of header from file */
#define PFE_HDRWRITE	-9	/* incomplte write of header to file */
#define PFE_INVALIDPAGE -10	/* invalid page number */
#define PFE_FILEOPEN	-11	/* file already open */
#define	PFE_FTABFULL	-12	/* file table is full */
#define PFE_FD		-13	/* invalid file descriptor */
#define PFE_EOF		-14	/* end of file */
#define PFE_PAGEFREE	-15	/* page already free */
#define PFE_PAGEUNFIXED	-16	/* page already unfixed */

/* Internal error: please report to the TA */
#define PFE_PAGEINBUF	-17	/* new page to be allocated already in buffer */
#define PFE_HASHNOTFOUND -18	/* hash table entry not found */
#define PFE_HASHPAGEEXIST -19	/* page already exist in hash table */


/* page size */
#define PF_PAGE_SIZE	4096

/* Buffer replacement policies */
#define PF_LRU		0
#define PF_MRU		1
#define PF_CLOCK	2

/* Default buffer pool size */
#define PF_DEFAULT_BUFS	64

/* Buffer pool statistics */
typedef struct PFStats {
    int logical_reads;
    int logical_writes;
    int physical_reads;
    int physical_writes;
    int buffer_hits;
    int buffer_misses;
    int current_buffer_size;
    int max_buffer_size;
    int replacement_policy;
} PFStats;

/* WAL support */
#define WAL_ENABLED 1
extern int WAL_enabled;

/* Debug tracing: off by default, enabled with TOYDB_DEBUG=1 in the environment.
   Callers on the page-access path would otherwise pay an fflush per call. */
extern int PF_Verbose;
#define PF_TRACE(...) do { if (PF_Verbose) fprintf(stderr, __VA_ARGS__); } while (0)

/* externs from the PF layer */
extern int PFerrno;		/* error number of last error */
extern int PFlogicalReads;
extern int PFlogicalWrites;
extern int PFphysicalReads;
extern int PFphysicalWrites;
extern int PF_OpenFile(char *fname, int policy);
extern void PF_Init(int max_bufs);  /* Initialize with configurable buffer pool size */
extern void PF_GetStats(PFStats *stats);  /* Get current buffer pool statistics */
extern void PF_ResetStats();  /* Reset statistics counters */
extern void PF_PrintError();

/* WAL functions */
extern int PF_WAL_Init(char *log_file);
extern int PF_WAL_Shutdown();
extern int PF_WAL_Checkpoint();

#endif /* PF_H */
