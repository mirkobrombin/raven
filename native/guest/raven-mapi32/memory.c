/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven mapi32 component: memory that is freed with the block it was asked for with. */
#include "mail.h"

typedef struct block {
	struct block *next;
	/* So that what follows is aligned for anything. */
	void *padding;
} block;

WCHAR *widen(const char *text)
{
	const int length = text ? MultiByteToWideChar(CP_ACP, 0, text, -1, NULL, 0) : 0;
	WCHAR *const wide = length ? HeapAlloc(GetProcessHeap(), 0, length * sizeof *wide) : NULL;
	if (wide)
		MultiByteToWideChar(CP_ACP, 0, text, -1, wide, length);
	return wide;
}

void drop(void *memory)
{
	if (memory)
		HeapFree(GetProcessHeap(), 0, memory);
}

SCODE WINAPI own_MAPIAllocateBuffer(ULONG size, void **out)
{
	block *made;
	if (!out)
		return MAPI_E_INVALID_PARAMETER;
	*out = NULL;
	if (size > MAXLONG || !(made = HeapAlloc(GetProcessHeap(), 0, sizeof *made + size)))
		return MAPI_E_NOT_ENOUGH_MEMORY;
	made->next = NULL;
	*out = made + 1;
	return S_OK;
}

SCODE WINAPI own_MAPIAllocateMore(ULONG size, void *with, void **out)
{
	block *const first = (block *)with - 1, *made;
	SCODE result;
	if (!with)
		return own_MAPIAllocateBuffer(size, out);
	if ((result = own_MAPIAllocateBuffer(size, out)))
		return result;
	made = (block *)*out - 1;
	do
		made->next = first->next;
	while (InterlockedCompareExchangePointer((void **)&first->next, made, made->next) != made->next);
	return S_OK;
}

ULONG WINAPI own_MAPIFreeBuffer(void *given)
{
	block *at = given ? (block *)given - 1 : NULL;
	while (at) {
		block *const next = at->next;
		HeapFree(GetProcessHeap(), 0, at);
		at = next;
	}
	return S_OK;
}

IMalloc *WINAPI own_MAPIGetDefaultMalloc(void)
{
	IMalloc *made = NULL;
	return SUCCEEDED(CoGetMalloc(1, &made)) ? made : NULL;
}
