/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven itss component: addresses of pages in compiled help files, its:, ms-its: and mk:@MSITStore:, and the protocol that reads them. */
#include "chm.h"

typedef struct {
	IUnknown inner;
	IInternetProtocol face;
	IInternetProtocolInfo info;
	IUnknown *outer;
	LONG references;
	chm *file;
	const entry *page;
	ULONGLONG at;
} protocol;

/* The part of an address after its scheme, or NULL when it is none of these. */
static const WCHAR *after_scheme(const WCHAR *address)
{
	static const WCHAR *const schemes[] = {L"ms-its:", L"its:", L"ms-itss:", L"mk:@MSITStore:"};
	int index;
	for (index = 0; index < (int)ARRAYSIZE(schemes); ++index)
		if (!StrCmpNIW(address, schemes[index], lstrlenW(schemes[index])))
			return address + lstrlenW(schemes[index]);
	return NULL;
}

/* Two colons part the file from the page within it. */
static const WCHAR *page_of(const WCHAR *address)
{
	const WCHAR *const found = StrStrW(address, L"::");
	return found ? found + 2 : NULL;
}

/* Takes the steps up and the empty ones out of a page's name. */
static void straighten(WCHAR *name)
{
	WCHAR *from = name, *to = name;
	while (*from) {
		const WCHAR *const end = StrChrW(from + 1, '/');
		const int length = end ? (int)(end - from) : lstrlenW(from);
		if (length == 3 && from[1] == '.' && from[2] == '.') {
			while (to > name && *--to != '/')
				;
			if (!end)
				*to++ = '/';
		} else if (length == 2 && from[1] == '.') {
			if (!end)
				*to++ = '/';
		} else {
			MoveMemory(to, from, length * sizeof *to);
			to += length;
		}
		from += length;
	}
	*to = 0;
}
