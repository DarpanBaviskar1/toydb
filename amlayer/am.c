# include <stdio.h>
# include "am.h"
# include "pf.h"


/* splits a leaf node */

AM_SplitLeaf(fileDesc,pageBuf,pageNum,attrLength,recId,value,status,index,key)
int fileDesc; /* file descriptor */
char *pageBuf; /* pointer to buffer */
int *pageNum; /* pagenumber of new leaf created */
int attrLength; 
int recId;
char *value; /* attribute value for insert */

int status; /* Whether key was found or not in the tree */
int index; /* place where key is to be inserted */
char *key; /* returns the key to be filled in the parent */
{

	AM_LEAFHEADER head,temphead; /* local header */
	AM_LEAFHEADER *header,*tempheader;
	char tempPage[PF_PAGE_SIZE]; /* temporary page for manipulation on the 
					         page */
	char *tempPageBuf,*tempPageBuf1;/* buffers for new pages to be
									    allocated */
	int errVal; 
	int tempPageNum,tempPageNum1;/* pagenumbers for pages to be allocated */

	/* initialise pointers to headers */
	header = &head;
	tempheader = &temphead;

	/* copy header from buffer */
	bcopy(pageBuf,header,AM_sl);

	/* compact half the keys into temporary page */
	AM_Compact(1,(header->numKeys)/2,pageBuf,tempPage,header);

	/* Allocate a new page for the other half of the leaf*/
	AM_TRACE("AM_SplitLeaf: allocating new page, fd=%d\n", fileDesc);
	errVal = PF_AllocPage(fileDesc,&tempPageNum,&tempPageBuf);
	AM_TRACE("AM_SplitLeaf: allocated pageNum=%d\n", tempPageNum);
	AM_Check;

	/* compact the other half keys */
	AM_Compact((header->numKeys)/2 + 1,header->numKeys
				      ,pageBuf,tempPageBuf,header);

	/*check where key has to be inserted */
	if (index <= ((header->numKeys)/2))
	{
		/*value to be inserted is in first half */
		errVal = AM_InsertintoLeaf(tempPage,attrLength,value,recId,
					   index,status);
	}
	else
	{
		/* value to be inserted in second half */
		index = index - ((header->numKeys)/2);
		errVal = AM_InsertintoLeaf(tempPageBuf,attrLength,value,
					   recId,index,status);
	}

	/* change the next leafpage of first half of leaf to second half */
	bcopy(tempPage,tempheader,AM_sl);
	tempheader->nextLeafPage = tempPageNum;
	bcopy(tempheader,tempPage,AM_sl);
	bcopy(tempPage,pageBuf,PF_PAGE_SIZE);

	/* copy the value of key to be written onto the parent */

	bcopy(tempPageBuf + AM_sl,key,attrLength);


	/*check if the split page is root */
	if ((*pageNum) == AM_RootPageNum)
	{
		/* the page being split is the root*/
		/* Allocate a new page for another leaf as a new root has
		to be created*/
		AM_TRACE("AM_SplitLeaf: allocating new root page, fd=%d\n", fileDesc);
		errVal = PF_AllocPage(fileDesc,&tempPageNum1,&tempPageBuf1);
		AM_TRACE("AM_SplitLeaf: allocated root pageNum=%d\n", tempPageNum1);
		AM_Check;

		AM_LeftPageNum = tempPageNum1; /* this will remain the
								   leftmost page hence*/

		/* copy the old first half(actually the root) into a new page */
		bcopy(pageBuf,tempPageBuf1,PF_PAGE_SIZE);
		/* Initialise the new root page */

		AM_FillRootPage(pageBuf,tempPageNum1,tempPageNum,key,
		header->attrLength ,header->maxKeys, header->fillFactor);
		errVal = PF_UnfixPage(fileDesc,tempPageNum1,TRUE);
		AM_Check;
	}

	errVal = PF_UnfixPage(fileDesc,*pageNum,TRUE);
	AM_Check;

	errVal = PF_UnfixPage(fileDesc,tempPageNum,TRUE);
	AM_Check;

	if ((*pageNum) == AM_RootPageNum)
		return(FALSE);
	else
	{
		*pageNum = tempPageNum;
		return(TRUE);
	}
}


/* Adds to the parent(on top of the path stack) attribute value and page Number*/
AM_AddtoParent(fileDesc,pageNum,value,attrLength)
int fileDesc;
int pageNum; /* page Number to be added to parent */
char *value; /*  pointer to attribute value to be added -
                 gives back the attribute value to be added to it's parent*/
int attrLength;

{
	char tempPage[PF_PAGE_SIZE];/* temporary page for manipulating page */
	int pageNumber; /* pageNumber of parent to which key is to be added-
				                                        got from stack*/
	int offset; /* Place in parent where key is to be added -
									got from stack*/
	int errVal;
	int pageNum1,pageNum2; /* pagenumber of new pages to be allocated */

	char *pageBuf,*pageBuf1,*pageBuf2;
	AM_INTHEADER head,*header;


	/* initialise header */
	header = &head;
	/* Get the top of stack values for the page number of the parent
							 and offset of the key */
	AM_TRACE("AM_AddtoParent: stack ptr=%d\n", AM_topofStackPtr);
	AM_topofStack(&pageNumber,&offset);
	AM_TRACE("AM_AddtoParent: got pageNumber=%d, offset=%d\n", pageNumber, offset);
	AM_PopStack();

	/* Get the parent node */
	AM_TRACE("AM_AddtoParent: calling PF_GetThisPage with fd=%d, pageNumber=%d\n", fileDesc, pageNumber);
	errVal = PF_GetThisPage(fileDesc,pageNumber,&pageBuf);
	AM_Check;

	/* copy the header from buffer */
	bcopy(pageBuf,header,AM_sint);

	/* check if there is room in this node for another key */
	if ((header->numKeys) < (header->maxKeys))
	{
		/* add the attribute value to the node */ 
		AM_AddtoIntPage(pageBuf,value,pageNum,header,offset);

		/* copy the updated header into buffer*/
		bcopy(header,pageBuf,AM_sint) ;

		errVal = PF_UnfixPage(fileDesc,pageNumber,TRUE);
		AM_Check;
		return(AME_OK);
	}
	else
	{
		/* not enough room for another key */ 
		errVal = PF_AllocPage(fileDesc,&pageNum1,&pageBuf1);
		AM_Check;

		/* split the internal node */
		AM_SplitIntNode(pageBuf,tempPage,pageBuf1,header,
						 value,pageNum,offset);

		/* check if page being split is root */
		if (pageNumber == AM_RootPageNum)
		{
			/* allocate a new page for a new root */
			errVal = PF_AllocPage(fileDesc,&pageNum2,&pageBuf2);
			AM_Check;

			/* copy the first half into another buffer */
			bcopy(tempPage,pageBuf2,PF_PAGE_SIZE);

			/* fill the header of new root page and the
			attribute value */
			AM_FillRootPage(pageBuf,pageNum2,pageNum1,value,
			header->attrLength, header->maxKeys, header->fillFactor);

			errVal = PF_UnfixPage(fileDesc,pageNumber,TRUE);
			AM_Check;

			errVal = PF_UnfixPage(fileDesc,pageNum1,TRUE);
			AM_Check;

			errVal = PF_UnfixPage(fileDesc,pageNum2,TRUE);
			AM_Check;

			return(AME_OK);
		}
		else
		{
			bcopy(tempPage,pageBuf,PF_PAGE_SIZE);

			errVal = PF_UnfixPage(fileDesc,pageNumber,TRUE);
			AM_Check;

			errVal = PF_UnfixPage(fileDesc,pageNum1,TRUE);
			AM_Check;

			/* recursive call to add to the parent of this 
			internal node*/
			errVal =  AM_AddtoParent(fileDesc,pageNum1,value,
						 attrLength);
			AM_Check;
		}
	}
	return(AME_OK);
}


/* adds a key to an internal node */
AM_AddtoIntPage(pageBuf,value,pageNum,header,offset)
char *pageBuf;
char *value; /* value to be added to the node */
int pageNum; /* page number of child to be inserted */
int offset; /* place where key is to be inserted */
AM_INTHEADER *header;

{
	int recSize, oldRecSize;
	int i;
	char keyBuf[AM_MAXATTRLENGTH];
	char tempPage[PF_PAGE_SIZE + AM_MAXATTRLENGTH];

	/* Handle prefix compression */
	if (header->prefixLength > 0 && AM_PrefixCompression) {
		oldRecSize = (header->attrLength - header->prefixLength) + AM_si;
	} else {
		oldRecSize = header->attrLength + AM_si;
	}

	recSize = header->attrLength + AM_si; /* Use uncompressed size for temp page */

	/* Read all existing keys and child pointers into temp page (uncompressed) */
	/* Copy first child pointer */
	if (header->prefixLength > 0 && AM_PrefixCompression) {
		bcopy(pageBuf + AM_sint + header->prefixLength, tempPage, AM_si);
	} else {
		bcopy(pageBuf + AM_sint, tempPage, AM_si);
	}

	/* Copy all keys and child pointers */
	for (i = 0; i < header->numKeys; i++) {
		AM_GetIntKey(pageBuf, header, i, keyBuf);
		bcopy(keyBuf, tempPage + AM_si + i * recSize, header->attrLength);

		/* Child pointer goes right after the key (attrLength bytes) */
		if (header->prefixLength > 0 && AM_PrefixCompression) {
			bcopy(pageBuf + AM_sint + header->prefixLength + (i+1) * oldRecSize,
			      tempPage + AM_si + i * recSize + header->attrLength, AM_si);
		} else {
			bcopy(pageBuf + AM_sint + (i+1) * oldRecSize,
			      tempPage + AM_si + i * recSize + header->attrLength, AM_si);
		}
	}

	/* Shift keys to the right of offset */
	for (i = header->numKeys - 1; i >= offset; i--) {
		bcopy(tempPage + AM_si + i * recSize,
		      tempPage + AM_si + (i+1) * recSize, recSize);
	}

	/* Insert new key */
	bcopy(value, tempPage + AM_si + offset * recSize, header->attrLength);
	/* Insert new child pointer (right after the key) */
	bcopy((char *)&pageNum, tempPage + AM_si + offset * recSize + header->attrLength, AM_si);

	/* Copy back to original page */
	bcopy(tempPage, pageBuf + AM_sint, AM_si + (header->numKeys + 1) * recSize);

	/* one more key added*/
	header->numKeys++;

	/* Apply prefix compression if enabled */
	if (AM_PrefixCompression) {
		AM_ApplyPrefixCompression(pageBuf, header);
	} else {
		header->prefixLength = 0;
	}

}


/* Fills the header and inserts a key into a new root */
AM_FillRootPage(pageBuf,pageNum1,pageNum2,value,attrLength,maxKeys,fillFactor)
char *pageBuf;/* buffer to new root */
int pageNum1,pageNum2;/* pagenumbers of it;s two children*/
char *value; /* attr value to be inserted */
short attrLength,maxKeys,fillFactor; /* some info about the header */

{
	AM_INTHEADER temphead,*tempheader;

	tempheader = &temphead;

	/* fill the header */
	tempheader->pageType = 'i';
	tempheader->attrLength = attrLength;
	tempheader->maxKeys = maxKeys;
	tempheader->fillFactor = fillFactor;
	tempheader->numKeys = 1;
	tempheader->prefixLength = 0;
	bcopy((char *)&pageNum1,pageBuf + AM_sint ,AM_si);
	bcopy(value,pageBuf + AM_sint + AM_si ,attrLength);
	bcopy((char *)&pageNum2,pageBuf + AM_sint + AM_si + attrLength,AM_si);
	bcopy(tempheader,pageBuf,AM_sint);

	/* Phase 3: Apply prefix compression if enabled */
	if (AM_PrefixCompression) {
		AM_ApplyPrefixCompression(pageBuf, tempheader);
	}
}


/* Split an internal node */
AM_SplitIntNode(pageBuf,pbuf1,pbuf2,header,value,pageNum,offset)
char *pageBuf;/* internal node to be split */
char *pbuf1,*pbuf2; /* the buffers for the two halves */
char *value; /*  pointer to key to be added and to be returned to parent*/
AM_INTHEADER *header;
int pageNum,offset;

{
	AM_INTHEADER temphead,*tempheader;
	int recSize, oldRecSize;
	char tempPage[PF_PAGE_SIZE + AM_MAXATTRLENGTH];/* temp page for
		                                               manipulating pageBuf */
	int length1,length2;
	int rightkeys;	/* keys that land in the second half */
	char keyBuf[AM_MAXATTRLENGTH];
	int i;

	tempheader = &temphead;

	/* Handle prefix compression - compute old record size */
	if (header->prefixLength > 0 && AM_PrefixCompression) {
		oldRecSize = (header->attrLength - header->prefixLength) + AM_si;
	} else {
		oldRecSize = header->attrLength + AM_si;
	}

	tempheader->pageType = header->pageType;
	tempheader->attrLength = header->attrLength;
	tempheader->maxKeys = header->maxKeys;
	tempheader->fillFactor = header->fillFactor;

	/* Read keys from possibly compressed page and build uncompressed temp page */
	recSize = header->attrLength + AM_si; /* Use uncompressed size for temp page */

	/* Copy first child pointer */
	bcopy(pageBuf + AM_sint, tempPage, AM_si);

	/* Copy keys and child pointers */
	for (i = 0; i < header->numKeys; i++) {
		/* Get key (handles prefix compression) */
		AM_GetIntKey(pageBuf, header, i, keyBuf);

		/* Copy key */
		bcopy(keyBuf, tempPage + AM_si + i * recSize, header->attrLength);

		/* Copy child pointer (right after the key).
		   In the page the entries are [child0][key0][child1][key1]..., so the
		   child that follows key i sits at (i+1) records past the header.
		   Reading it at AM_sint + AM_si + i*recSize names the key itself and
		   writes a key into a child slot, which sends later searches to a page
		   number that is really a search key. */
		if (header->prefixLength > 0 && AM_PrefixCompression) {
			bcopy(pageBuf + AM_sint + header->prefixLength + (i+1) * oldRecSize,
			      tempPage + AM_si + i * recSize + header->attrLength, AM_si);
		} else {
			bcopy(pageBuf + AM_sint + (i+1) * oldRecSize,
			      tempPage + AM_si + i * recSize + header->attrLength, AM_si);
		}
	}

	/* Now insert the new key/value at the right position */
	length1 = AM_si + (offset * recSize);
	/* Shift keys to the right of offset */
	for (i = header->numKeys - 1; i >= offset; i--) {
		bcopy(tempPage + AM_si + i * recSize,
		      tempPage + AM_si + (i+1) * recSize, recSize);
	}
	/* Insert new key */
	bcopy(value, tempPage + AM_si + offset * recSize, header->attrLength);
	/* Insert new child pointer (right after the key) */
	bcopy((char *)&pageNum, tempPage + AM_si + offset * recSize + header->attrLength, AM_si);

	/* number of keys in each half (now header->numKeys + 1) */
	length1 = (header->numKeys + 1) / 2;
	/* the promoted key is the one just past the left half, so the right half
	   keeps whatever is left of the header->numKeys older keys */
	rightkeys = header->numKeys - length1;

	length2 = AM_si + length1 * recSize;
	/* copy the first half into pbuf1 */
	bcopy(tempPage, pbuf1 + AM_sint, length2);
	tempheader->numKeys = length1;
	tempheader->prefixLength = 0;

	/* copy header into pbuf1 */
	bcopy(tempheader, pbuf1, AM_sint);

	/* copy the middle key into value to be passed back to parent */
	bcopy(tempPage + AM_si + length1 * recSize, value, header->attrLength);

	/* copy the second half into pbuf2 */
	length2 = AM_si + rightkeys * recSize;
	bcopy(tempPage + AM_si + length1 * recSize + header->attrLength,
	      pbuf2 + AM_sint, length2);
	tempheader->numKeys = rightkeys;
	tempheader->prefixLength = 0;
	bcopy(tempheader, pbuf2, AM_sint);

	/* Apply prefix compression to both new pages if enabled. The header has to
	   be written back afterwards: ApplyPrefixCompression only records the chosen
	   prefix length in the struct, and a page whose header disagrees with its
	   entries cannot be searched. */
	if (AM_PrefixCompression) {
		tempheader->numKeys = length1;
		tempheader->prefixLength = 0;
		AM_ApplyPrefixCompression(pbuf1, tempheader);
		bcopy(tempheader, pbuf1, AM_sint);

		tempheader->numKeys = rightkeys;
		tempheader->prefixLength = 0;
		AM_ApplyPrefixCompression(pbuf2, tempheader);
		bcopy(tempheader, pbuf2, AM_sint);
	}
}

bcopy(char* s1, char *s2, int nbytes)
{
memcpy(s2,s1,nbytes);
}

/* Phase 3: Compute common prefix length among keys in an internal node */
AM_ComputePrefixLength(pageBuf, header)
char *pageBuf;
AM_INTHEADER *header;
{
	int recSize;
	char *key1, *key2;
	int i, j;
	int prefixLen = 0;
	int attrLength = header->attrLength;

	if (header->numKeys <= 1 || !AM_PrefixCompression)
		return 0;

	recSize = attrLength + AM_si;

	/* Get first key (after header + first child pointer) */
	key1 = pageBuf + AM_sint + AM_si;

	/* Compare with all other keys to find common prefix */
	for (i = 1; i < header->numKeys; i++) {
		key2 = pageBuf + AM_sint + AM_si + i * recSize;

		/* Find common prefix between key1 and key2 */
		for (j = prefixLen; j < attrLength; j++) {
			if (key1[j] != key2[j])
				break;
		}
		prefixLen = j;

		if (prefixLen == 0)
			break;
	}

	return prefixLen;
}

/* Phase 3: Apply prefix compression to an internal node page */
AM_ApplyPrefixCompression(pageBuf, header)
char *pageBuf;
AM_INTHEADER *header;
{
	int recSize, newRecSize;
	char *src, *dst;
	char prefix[AM_MAXATTRLENGTH];
	int prefixLen;
	int i;
	static char tempPage[PF_PAGE_SIZE];  /* temporary buffer for compressed page */

	if (!AM_PrefixCompression || header->numKeys <= 1) {
		header->prefixLength = 0;
		return;
	}

	recSize = header->attrLength + AM_si;
	prefixLen = AM_ComputePrefixLength(pageBuf, header);

	if (prefixLen == 0) {
		header->prefixLength = 0;
		return;
	}

	/* Copy prefix to temporary buffer (from first key, after first child) */
	bcopy(pageBuf + AM_sint + AM_si, prefix, prefixLen);

	/* New record size: suffix length + child pointer */
	newRecSize = (header->attrLength - prefixLen) + AM_si;

	/* Build compressed page in temp buffer */
	/* Layout: Header | prefix[prefixLen] | child0 | suffix0 | child1 | suffix1 | ... */

	/* Copy prefix after header */
	bcopy(prefix, tempPage + AM_sint, prefixLen);

	/* Copy first child pointer */
	bcopy(pageBuf + AM_sint, tempPage + AM_sint + prefixLen, AM_si);

	/* Copy each key's suffix and next child pointer */
	for (i = 0; i < header->numKeys; i++) {
		/* Source: uncompressed format in pageBuf */
		src = pageBuf + AM_sint + i * recSize;

		/* Destination: compressed format in tempPage */
		dst = tempPage + AM_sint + prefixLen + i * newRecSize;

		/* Copy suffix (key without prefix) */
		bcopy(src + AM_si + prefixLen, dst + AM_si, header->attrLength - prefixLen);

		/* Copy next child pointer */
		bcopy(src + recSize, dst + AM_si + (header->attrLength - prefixLen), AM_si);
	}

	/* Copy the compressed data back to pageBuf (after header) */
	bcopy(tempPage + AM_sint, pageBuf + AM_sint,
	      prefixLen + (header->numKeys + 1) * newRecSize);

	header->prefixLength = prefixLen;
}

/* Phase 3: Get key from internal node with prefix compression */
AM_GetIntKey(pageBuf, header, index, keyBuf)
char *pageBuf;
AM_INTHEADER *header;
int index;
char *keyBuf;
{
	int recSize;
	char *keyPtr;

	if (header->prefixLength > 0 && AM_PrefixCompression) {
		recSize = (header->attrLength - header->prefixLength) + AM_si;
		/* Prefix is stored after header */
		bcopy(pageBuf + AM_sint, keyBuf, header->prefixLength);
		/* Suffix is after child pointer */
		keyPtr = pageBuf + AM_sint + header->prefixLength + index * recSize + AM_si;
		bcopy(keyPtr, keyBuf + header->prefixLength, header->attrLength - header->prefixLength);
	} else {
		recSize = header->attrLength + AM_si;
		keyPtr = pageBuf + AM_sint + AM_si + index * recSize;
		bcopy(keyPtr, keyBuf, header->attrLength);
	}
}
