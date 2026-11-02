# include <stdlib.h>
# include "am.h"

int AM_RootPageNum = 0;
int AM_LeftPageNum = 0;
int AM_Errno;

int AM_Verbose = 0;

__attribute__((constructor)) static void AM_SetVerboseFromEnv()
{
	if (getenv("TOYDB_DEBUG") != NULL)
		AM_Verbose = 1;
}
