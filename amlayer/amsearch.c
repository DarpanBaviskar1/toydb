# include <stdio.h>
# include <string.h>
# include "am.h"
# include "pf.h"

/* searches for a key in a binary tree - returns FOUND or NOTFOUND and
returns the pagenumber and the offset where key is present or could 
be inserted */
AM_Search(fileDesc,attrType,attrLength,value,pageNum,pageBuf,indexPtr)
int fileDesc;
char attrType;
int attrLength;
char *value;
int *pageNum;
char **pageBuf;
int *indexPtr;

{
	int errVal;
	int nextPage;
	int retval;
	AM_LEAFHEADER lhead,*lheader;
	AM_INTHEADER ihead,*iheader;

        /* initialise the headeers */	
	lheader = &lhead;
	iheader = &ihead;

	/* The descent below pushes one entry per level and callers such as
	   AM_AddtoParent pop them back. Only AM_InsertEntry used to reset the
	   stack, so scan opens accumulated pushes and walked AM_Stack off the
	   end. Resetting here keeps the stack holding exactly this path. */
	AM_EmptyStack();

        /* get the root of the B+ tree */

	errVal = PF_GetFirstPage(fileDesc,pageNum,pageBuf);
	AM_Check;
	if (**pageBuf == 'l' ) 
	{
		bcopy(*pageBuf,lheader,AM_sl);
		if (lheader->attrLength != attrLength)
		{
			/* a rejected search still has to hand the page back */
			errVal = PF_UnfixPage(fileDesc,*pageNum,FALSE);
			if (errVal != PFE_OK)
				return(AME_PF);
			return(AME_INVALIDATTRLENGTH);
		}
		
	}
	else
	{
		bcopy(*pageBuf,iheader,AM_sint);
		if (iheader->attrLength != attrLength)
		{
			errVal = PF_UnfixPage(fileDesc,*pageNum,FALSE);
			if (errVal != PFE_OK)
				return(AME_PF);
			return(AME_INVALIDATTRLENGTH);
		}
	}
	/* find the leaf at which key is present or can be inserted */
	while ((**pageBuf) != 'l')
	{
		nextPage = AM_BinSearch(*pageBuf,attrType,attrLength,value,
					indexPtr,iheader);

		AM_PushStack(*pageNum,*indexPtr);
		AM_TRACE("AM_Search: pushed pageNum=%d, indexPtr=%d, stack ptr=%d\n", *pageNum, *indexPtr, AM_topofStackPtr);

		errVal = PF_UnfixPage(fileDesc,*pageNum,FALSE);
		AM_Check;

		*pageNum = nextPage;

		errVal = PF_GetThisPage(fileDesc,*pageNum,pageBuf);
		AM_Check;

		if (**pageBuf == 'l' ) 
		{
			bcopy(*pageBuf,lheader,AM_sl);
			if (lheader->attrLength != attrLength)
			{
				errVal = PF_UnfixPage(fileDesc,*pageNum,FALSE);
				if (errVal != PFE_OK)
					return(AME_PF);
				return(AME_INVALIDATTRLENGTH);
			}
		}
		else
		{
			bcopy(*pageBuf,iheader,AM_sint);
			if (iheader->attrLength != attrLength)
			{
				errVal = PF_UnfixPage(fileDesc,*pageNum,FALSE);
				if (errVal != PFE_OK)
					return(AME_PF);
				return(AME_INVALIDATTRLENGTH);
			}
		}
	}
	return(AM_SearchLeaf(*pageBuf,attrType,attrLength,value,indexPtr,lheader));
}


/* Finds the place (index) from where the next page to be followed is got*/
AM_BinSearch(pageBuf,attrType,attrLength,value,indexPtr,header)
char *pageBuf;
char attrType; 
int attrLength;
char *value;
int *indexPtr;  
AM_INTHEADER *header;

{
	int low,high,mid;
	int compareVal;
	int recSize;
	int pageNum;
	char keyBuf[AM_MAXATTRLENGTH];

	/* Handle prefix compression */
	if (header->prefixLength > 0 && AM_PrefixCompression) {
		recSize = (header->attrLength - header->prefixLength) + AM_si;
	} else {
		recSize = AM_si  + attrLength;
	}
	low = 1;
	high = header->numKeys;

	while ((high - low ) > 1)
	{
		mid = (low + high) / 2;

		AM_GetIntKey(pageBuf, header, mid - 1, keyBuf);
		compareVal = AM_Compare(keyBuf, attrType, attrLength, value); 
		
		if (compareVal < 0) 
			high = mid - 1 ;
		else if (compareVal > 0)
			low = mid + 1;
		else 
	        {   
			if (header->prefixLength > 0 && AM_PrefixCompression) {
				bcopy(pageBuf + AM_sint + header->prefixLength + mid * recSize,
				      (char *)&pageNum, AM_si);
			} else {
				bcopy(pageBuf + AM_sint + mid * recSize, (char *)&pageNum, AM_si);
			}
			*indexPtr = mid;
			return(pageNum);
	        }
	}

	/* check the border cases */
	if ((high - low) == 0) {
		AM_GetIntKey(pageBuf, header, low - 1, keyBuf);
		if(AM_Compare(keyBuf, attrType, attrLength, value) < 0)
		{
			if (header->prefixLength > 0 && AM_PrefixCompression) {
				bcopy(pageBuf + AM_sint + header->prefixLength + (low-1) * recSize,
				      (char *)&pageNum, AM_si);
			} else {
				bcopy(pageBuf + AM_sint + (low-1) * recSize, (char *)&pageNum, AM_si);
			}
			*indexPtr = low -1;
			return(pageNum);
		}
		else
		{
			if (header->prefixLength > 0 && AM_PrefixCompression) {
				bcopy(pageBuf + AM_sint + header->prefixLength + low * recSize,
				      (char *)&pageNum, AM_si);
			} else {
				bcopy(pageBuf + AM_sint + low * recSize, (char *)&pageNum, AM_si);
			}
			*indexPtr = low;
			return(pageNum);
		}
	}

	if ((high - low) == 1) {
		AM_GetIntKey(pageBuf, header, low - 1, keyBuf);
		if(AM_Compare(keyBuf, attrType, attrLength, value) < 0)
		{
			if (header->prefixLength > 0 && AM_PrefixCompression) {
				bcopy(pageBuf + AM_sint + header->prefixLength + (low-1) * recSize,
				      (char *)&pageNum, AM_si);
			} else {
				bcopy(pageBuf + AM_sint + (low-1) * recSize, (char *)&pageNum, AM_si);
			}
			*indexPtr = low -1;
			return(pageNum);
		}
		else {
			AM_GetIntKey(pageBuf, header, low, keyBuf);
			if(AM_Compare(keyBuf, attrType, attrLength, value) < 0)
			{
				if (header->prefixLength > 0 && AM_PrefixCompression) {
					bcopy(pageBuf + AM_sint + header->prefixLength + low * recSize,
					      (char *)&pageNum, AM_si);
				} else {
					bcopy(pageBuf + AM_sint + low * recSize, (char *)&pageNum, AM_si);
				}
				*indexPtr = low;
				return(pageNum);
			}
			else 
	        {
				if (header->prefixLength > 0 && AM_PrefixCompression) {
					bcopy(pageBuf + AM_sint + header->prefixLength + (low+1) * recSize,
					      (char *)&pageNum, AM_si);
				} else {
					bcopy(pageBuf + AM_sint + (low+1) * recSize, (char *)&pageNum, AM_si);
				}
				*indexPtr = low + 1;
				return(pageNum);
	        }
	}
	}  /* Close if ((high - low) == 1) */

	/* Default return for empty node case (numKeys == 0) */
	*indexPtr = 0;
	return(AM_NULL_PAGE);
}


/* search a leaf node for the key- returns the place where it is found or can
be inserted */
AM_SearchLeaf(pageBuf,attrType,attrLength,value,indexPtr,header)
char *pageBuf;
char attrType;
int attrLength;
char *value;
int *indexPtr;
AM_LEAFHEADER *header;


{
	int low,high,mid;
	int compareVal;
	int recSize;

	recSize = AM_ss + attrLength;
	low = 1;
	high = header->numKeys;

	if (high == 0) 
	{
		*indexPtr = 1;
		return(AM_NOT_FOUND);
	}

	while ((high - low ) > 1)
	{
		mid = (low +high) / 2;

		compareVal = AM_Compare(pageBuf + AM_sl + (mid - 1)*recSize,
		attrType,attrLength,value);

		if (compareVal < 0) 
			high = mid - 1 ;
		else if (compareVal > 0)
			low = mid + 1;
		else 
		    {   
			*indexPtr = mid;
			return(AM_FOUND);
		}
	}

	if ((high - low) == 0)
	{ 
		compareVal = AM_Compare(pageBuf+AM_sl+(low - 1)*recSize,
		attrType ,attrLength, value);


		if (compareVal < 0)
		{
			*indexPtr = low; 
			return(AM_NOT_FOUND);
		}
		else if (compareVal > 0)
		{
			*indexPtr = low + 1;
			return(AM_NOT_FOUND);
		}
		else 
		{
			*indexPtr = low;
			return(AM_FOUND);
		}
	}

	if ((high - low) == 1)
	{
		compareVal = AM_Compare(pageBuf+AM_sl+(low - 1)*recSize,
		attrType ,attrLength, value); 

		if (compareVal < 0)
		{
			*indexPtr = low; 
			return(AM_NOT_FOUND);
		}
		else if (compareVal == 0)
		{
			*indexPtr = low;
			return(AM_FOUND);
		}
		else
		{ 
			compareVal = AM_Compare(pageBuf+AM_sl+low*recSize,
			attrType, attrLength, value);

			if (compareVal < 0)
			{
				*indexPtr = low + 1;
				return(AM_NOT_FOUND);
			}
			else if (compareVal > 0) 
			{
				*indexPtr = low + 2;
				return(AM_NOT_FOUND);
			}
			else
			{
				*indexPtr = low + 1;
				return(AM_FOUND);
			}
		}
	}

}


/* Compare value in bufPtr with value in valPtr - returns -1 ,0 or 1 according
to whether value in valPtr is less than , equal to or greater than value 
in BufPtr*/
AM_Compare(bufPtr,attrType,attrLength,valPtr)
char *bufPtr;
char attrType;
char *valPtr;
int attrLength;

{
	int bufint,valint;
	float buffloat,valfloat;

	switch(attrType)
	{
	case 'i' : 
		{
			bcopy(bufPtr,(char *)&bufint,AM_si);
			bcopy(valPtr,(char *)&valint,AM_si);
			if (valint < bufint) return(-1);
			else if (valint > bufint) return(1);
			else return(0);
		}
	case 'f' : 
		{
			bcopy(bufPtr,(char *)&buffloat,AM_sf);
			bcopy(valPtr,(char *)&valfloat,AM_sf);
			if (valfloat < buffloat) return(-1);
			else if (valfloat > buffloat) return(1);
			else return(0);
		}
	case 'c' : 
		{
			return(strncmp(valPtr,bufPtr,attrLength));
		}
	}
}
