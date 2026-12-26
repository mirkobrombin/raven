/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven winhttpcom component: one exchange with a server, on the caller's thread or on one of its own. */
#include "winhttpcom.h"

static void apply_options(const http *self)
{
	DWORD value;
	WinHttpSetTimeouts(self->request, self->timeouts[0], self->timeouts[1], self->timeouts[2], self->timeouts[3]);
	value = !self->options[WinHttpRequestOption_EnableRedirects] ? WINHTTP_OPTION_REDIRECT_POLICY_NEVER : self->options[WinHttpRequestOption_EnableHttpsToHttpRedirects]
		? WINHTTP_OPTION_REDIRECT_POLICY_ALWAYS : WINHTTP_OPTION_REDIRECT_POLICY_DISALLOW_HTTPS_TO_HTTP;
	WinHttpSetOption(self->request, WINHTTP_OPTION_REDIRECT_POLICY, &value, sizeof value);
	value = self->options[WinHttpRequestOption_MaxAutomaticRedirects];
	WinHttpSetOption(self->request, WINHTTP_OPTION_MAX_HTTP_AUTOMATIC_REDIRECTS, &value, sizeof value);
	if ((value = self->options[WinHttpRequestOption_SslErrorIgnoreFlags]))
		WinHttpSetOption(self->request, WINHTTP_OPTION_SECURITY_FLAGS, &value, sizeof value);
}

/* Reads what the server says to its end. */
static DWORD read_answer(http *self)
{
	DWORD room = 0;
	for (;;) {
		DWORD waiting = 0, got = 0;
		if (!WinHttpQueryDataAvailable(self->request, &waiting))
			return GetLastError();
		if (!waiting)
			return 0;
		if (self->answer_size + waiting > room) {
			BYTE *grown;
			room = max(room * 2, self->answer_size + waiting);
			if (!(grown = allocate(room)))
				return ERROR_NOT_ENOUGH_MEMORY;
			if (self->answer)
				memcpy(grown, self->answer, self->answer_size);
			release_memory(self->answer);
			self->answer = grown;
		}
		if (!WinHttpReadData(self->request, self->answer + self->answer_size, waiting, &got))
			return GetLastError();
		if (!got)
			return 0;
		events_tell(self, EVENT_DATA, self->answer + self->answer_size, got);
		self->answer_size += got;
	}
}

static void exchange(http *self)
{
	self->failure = 0;
	if (!WinHttpSendRequest(self->request, WINHTTP_NO_ADDITIONAL_HEADERS, 0, self->body, self->body_size, self->body_size, 0) || !WinHttpReceiveResponse(self->request, NULL))
		self->failure = GetLastError();
	if (!self->failure) {
		events_tell(self, EVENT_START, NULL, 0);
		self->failure = read_answer(self);
	}
	self->state = STATE_ANSWERED;
	if (self->failure)
		events_tell(self, EVENT_ERROR, NULL, self->failure);
	else
		events_tell(self, EVENT_FINISHED, NULL, 0);
}

static DWORD WINAPI exchange_thread(void *context)
{
	http *const self = context;
	exchange(self);
	SetEvent(self->arrived);
	return 0;
}

HRESULT exchange_start(http *self)
{
	apply_options(self);
	self->state = STATE_SENT;
	if (!self->asynchronous) {
		exchange(self);
		if (!self->failure)
			return S_OK;
		self->state = STATE_OPEN;
		return refused(self->failure);
	}
	if (!self->arrived && !(self->arrived = CreateEventW(NULL, TRUE, FALSE, NULL)))
		return refused(GetLastError());
	ResetEvent(self->arrived);
	if ((self->worker = CreateThread(NULL, 0, exchange_thread, self, 0, NULL)))
		return S_OK;
	self->state = STATE_OPEN;
	return refused(GetLastError());
}

/* Messages go on meanwhile, those that tell the listeners among them. */
BOOL exchange_wait(http *self, DWORD timeout)
{
	const DWORD started = GetTickCount();
	if (!self->worker)
		return TRUE;
	for (;;) {
		const DWORD spent = GetTickCount() - started;
		const DWORD seen = MsgWaitForMultipleObjects(1, &self->arrived, FALSE, timeout == INFINITE ? INFINITE : spent < timeout ? timeout - spent : 0, QS_ALLINPUT);
		MSG message;
		while (PeekMessageW(&message, NULL, 0, 0, PM_REMOVE)) {
			if (message.message == WM_QUIT) {
				PostQuitMessage((int)message.wParam);
				return seen == WAIT_OBJECT_0;
			}
			TranslateMessage(&message);
			DispatchMessageW(&message);
		}
		if (seen == WAIT_OBJECT_0)
			return TRUE;
		if (seen != WAIT_OBJECT_0 + 1)
			return FALSE;
	}
}

/* Gives up what goes on: closing the request ends the calls the other thread waits in. */
void exchange_end(http *self)
{
	if (self->worker) {
		if (WaitForSingleObject(self->arrived, 0) != WAIT_OBJECT_0 && self->request) {
			self->aborted = TRUE;
			WinHttpCloseHandle(self->request);
			self->request = NULL;
		}
		while (MsgWaitForMultipleObjects(1, &self->worker, FALSE, INFINITE, QS_SENDMESSAGE) == WAIT_OBJECT_0 + 1) {
			MSG message;
			PeekMessageW(&message, NULL, 0, 0, PM_NOREMOVE | PM_QS_SENDMESSAGE);
		}
		CloseHandle(self->worker);
		self->worker = NULL;
	}
	if (self->arrived)
		CloseHandle(self->arrived);
	self->arrived = NULL;
}
