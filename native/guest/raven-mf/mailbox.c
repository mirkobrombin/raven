/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven mf component: the letter box of a media session. */
#include "mailbox.h"

typedef struct post {
	struct post *next;
	letter letter;
} post;

struct mailbox {
	LONG references;
	CRITICAL_SECTION lock;
	HANDLE bell;
	post *first, *last;
	BOOL closed;
};

struct listener {
	IMFAsyncCallback face;
	LONG references;
	mailbox *box;
	IMFMediaEventGenerator *generator;
	void *volatile subject;
};

HRESULT make_mailbox(mailbox **out)
{
	mailbox *const box = LocalAlloc(LPTR, sizeof *box);
	if (!box)
		return E_OUTOFMEMORY;
	if (!(box->bell = CreateEventW(NULL, FALSE, FALSE, NULL))) {
		LocalFree(box);
		return HRESULT_FROM_WIN32(GetLastError());
	}
	box->references = 1;
	InitializeCriticalSection(&box->lock);
	*out = box;
	return S_OK;
}

BOOL take_letter(mailbox *box, letter *out)
{
	post *taken;
	EnterCriticalSection(&box->lock);
	if ((taken = box->first) && !(box->first = taken->next))
		box->last = NULL;
	LeaveCriticalSection(&box->lock);
	if (!taken)
		return FALSE;
	*out = taken->letter;
	LocalFree(taken);
	return TRUE;
}

static void release_box(mailbox *box)
{
	if (InterlockedDecrement(&box->references))
		return;
	CloseHandle(box->bell);
	DeleteCriticalSection(&box->lock);
	LocalFree(box);
}

void close_mailbox(mailbox *box)
{
	letter left;
	EnterCriticalSection(&box->lock);
	box->closed = TRUE;
	LeaveCriticalSection(&box->lock);
	while (take_letter(box, &left)) {
		IMFMediaEvent_Release(left.event);
		release_listener(left.from);
	}
	release_box(box);
}

void ring_mailbox(mailbox *box) { SetEvent(box->bell); }
void wait_mailbox(mailbox *box) { WaitForSingleObject(box->bell, INFINITE); }
