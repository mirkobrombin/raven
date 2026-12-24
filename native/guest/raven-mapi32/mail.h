/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven mapi32 component: what its files share. */
#ifndef RAVEN_MAPI32_MAIL_H
#define RAVEN_MAPI32_MAIL_H

#define COBJMACROS
#include <windows.h>
#include <mapix.h>
#include <mapi.h>

/* The user's mail program writes a message (nt/sandbox_api.cpp): a mailto address and the files that go with it, each ended by a zero. */
__declspec(dllimport) BOOL WINAPI RavenComposeMail(const WCHAR *address, const WCHAR *files);

/* Text of the code page as wide characters, for HeapFree of the process heap; NULL for none. */
WCHAR *widen(const char *text);
void drop(void *memory);

ULONG WINAPI own_MAPISendMailW(LHANDLE session, ULONG_PTR parent, lpMapiMessageW message, FLAGS flags, ULONG reserved);
SCODE WINAPI own_MAPIAllocateBuffer(ULONG size, void **out);
SCODE WINAPI own_MAPIAllocateMore(ULONG size, void *with, void **out);
ULONG WINAPI own_MAPIFreeBuffer(void *block);

#endif
