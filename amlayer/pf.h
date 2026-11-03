/* pf.h: AM-layer view of the paged-file interface.
   The authoritative header is ../pflayer/pf.h; this forward keeps a single
   copy of the declarations so the two layers cannot drift apart. */
#include "../pflayer/pf.h"

/* Page operations that the AM layer calls but the PF header leaves to the
   client programs to declare. */
extern int PF_CreateFile(char *fname);
extern int PF_DestroyFile(char *fname);
extern int PF_GetFirstPage(int fd, int *pagenum, char **pagebuf);
extern int PF_GetThisPage(int fd, int pagenum, char **pagebuf);
extern int PF_AllocPage(int fd, int *pagenum, char **pagebuf);
extern int PF_UnfixPage(int fd, int pagenum, int dirty);
extern int PF_CloseFile(int fd);
