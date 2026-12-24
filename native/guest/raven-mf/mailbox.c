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

static void put(mailbox *box, listener *from, IMFMediaEvent *event)
{
	post *const added = LocalAlloc(LPTR, sizeof *added);
	BOOL kept = FALSE;
	if (added) {
		added->letter = (letter){from, event};
		IMFAsyncCallback_AddRef(&from->face);
		EnterCriticalSection(&box->lock);
		if ((kept = !box->closed)) {
			if (box->last)
				box->last->next = added;
			else
				box->first = added;
			box->last = added;
		}
		LeaveCriticalSection(&box->lock);
	}
	if (kept) {
		SetEvent(box->bell);
		return;
	}
	IMFMediaEvent_Release(event);
	if (added) {
		release_listener(from);
		LocalFree(added);
	}
}

/* ---- listening ---- */

static ULONG WINAPI face_reference(IMFAsyncCallback *self) { return (ULONG)InterlockedIncrement(&((listener *)self)->references); }

static ULONG WINAPI face_release(IMFAsyncCallback *face)
{
	listener *const self = (listener *)face;
	const LONG left = InterlockedDecrement(&self->references);
	if (left)
		return (ULONG)left;
	IMFMediaEventGenerator_Release(self->generator);
	release_box(self->box);
	LocalFree(self);
	return 0;
}

static HRESULT WINAPI face_query(IMFAsyncCallback *self, REFIID iid, void **out)
{
	if (!out)
		return E_POINTER;
	*out = same(iid, &IID_IUnknown) || same(iid, &IID_IMFAsyncCallback) ? self : NULL;
	if (!*out)
		return E_NOINTERFACE;
	face_reference(self);
	return S_OK;
}

static HRESULT WINAPI face_parameters(IMFAsyncCallback *self, DWORD *flags, DWORD *queue) { return E_NOTIMPL; }

static HRESULT WINAPI face_invoke(IMFAsyncCallback *face, IMFAsyncResult *result)
{
	listener *const self = (listener *)face;
	IMFMediaEvent *event;
	if (SUCCEEDED(IMFMediaEventGenerator_EndGetEvent(self->generator, result, &event))) {
		if (self->subject)
			put(self->box, self, event);
		else
			IMFMediaEvent_Release(event);
		if (self->subject)
			IMFMediaEventGenerator_BeginGetEvent(self->generator, face, NULL);
	}
	return S_OK;
}

static IMFAsyncCallbackVtbl face_table = {face_query, face_reference, face_release, face_parameters, face_invoke};

HRESULT listen_to(mailbox *box, IUnknown *generator, void *subject, listener **out)
{
	listener *const self = LocalAlloc(LPTR, sizeof *self);
	HRESULT status;
	if (!self)
		return E_OUTOFMEMORY;
	if (FAILED(status = IUnknown_QueryInterface(generator, &IID_IMFMediaEventGenerator, (void **)&self->generator))) {
		LocalFree(self);
		return status;
	}
	self->face.lpVtbl = &face_table;
	self->references = 1;
	self->box = box;
	InterlockedIncrement(&box->references);
	self->subject = subject;
	if (FAILED(status = IMFMediaEventGenerator_BeginGetEvent(self->generator, &self->face, NULL))) {
		face_release(&self->face);
		return status;
	}
	*out = self;
	return S_OK;
}

void *subject_of(listener *self) { return self->subject; }
void stop_listening(listener *self) { InterlockedExchangePointer((void *volatile *)&self->subject, NULL); }
void release_listener(listener *self) { face_release(&self->face); }
