/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven winhttpcom component: WinHttp.WinHttpRequest.5.1, the HTTP client of scripts, over the functions of winhttp.dll. */
#ifndef RAVEN_WINHTTPCOM_H
#define RAVEN_WINHTTPCOM_H

#ifndef UNICODE
#define UNICODE
#endif
#include "../raven-dual/dual.h"
#include <httprequest.h>
#include <winhttp.h>
#include <shlwapi.h>
#include <olectl.h>
#include <stddef.h>

/* What the tool chain's header lacks: the errors of certificates a request may overlook, and those who listen. */
#define SslErrorFlag_Ignore_All 0x3300
DEFINE_GUID(IID_IWinHttpRequestEvents, 0xf97f4e15, 0xb787, 0x4212, 0x80, 0xd1, 0xd3, 0x80, 0xcb, 0xbf, 0x98, 0x2e);

typedef struct IWinHttpRequestEvents IWinHttpRequestEvents;
typedef struct {
	HRESULT (WINAPI *QueryInterface)(IWinHttpRequestEvents *self, REFIID riid, void **out);
	ULONG (WINAPI *AddRef)(IWinHttpRequestEvents *self);
	ULONG (WINAPI *Release)(IWinHttpRequestEvents *self);
	void (WINAPI *OnResponseStart)(IWinHttpRequestEvents *self, LONG status, BSTR kind);
	void (WINAPI *OnResponseDataAvailable)(IWinHttpRequestEvents *self, SAFEARRAY **data);
	void (WINAPI *OnResponseFinished)(IWinHttpRequestEvents *self);
	void (WINAPI *OnError)(IWinHttpRequestEvents *self, LONG number, BSTR description);
} IWinHttpRequestEventsVtbl;
struct IWinHttpRequestEvents {
	const IWinHttpRequestEventsVtbl *lpVtbl;
};

/* How far a request has come. */
enum { STATE_NEW, STATE_OPEN, STATE_SENT, STATE_ANSWERED };

#define OPTIONS (WinHttpRequestOption_RejectUserpwd + 1)

typedef struct {
	IConnectionPointContainer container;
	IConnectionPoint point;
	/* Those who listen, by the cookie each has, which is its place and one. */
	IUnknown *listeners[8];
	/* Where a thread with messages is told, so that listeners are called on it. */
	HWND window;
} hearing;

typedef struct {
	thing base;
	hearing events;
	int state;
	HINTERNET session, connection, request;
	BOOL asynchronous, aborted;
	LONG autologon;
	DWORD options[OPTIONS];
	WCHAR *agent, *url;
	LONG timeouts[4];
	DWORD proxy_kind;
	WCHAR *proxy, *bypass;
	/* The answer, whole. */
	BYTE *answer;
	DWORD answer_size;
	/* What goes on beside the program, what it sends and how it ended. */
	HANDLE worker, arrived;
	BYTE *body;
	DWORD body_size, failure;
} http;

HRESULT http_create(IDispatch **out);
WCHAR *copy_text(const WCHAR *text);
HRESULT refused(DWORD code);
/* A header of the answer, or all of them, for the caller to release. */
WCHAR *answer_header(const http *self, DWORD which, const WCHAR *name);

/* ---- exchange.c ---- */

/* Sends and reads the answer; the body is the request's own from here on. */
HRESULT exchange_start(http *self);
/* Whether the answer has come within the time, in milliseconds. */
BOOL exchange_wait(http *self, DWORD timeout);
void exchange_end(http *self);

/* ---- events.c ---- */

void events_start(http *self);
void events_end(http *self);
HRESULT events_face(thing *self, REFIID riid, void **out);
enum { EVENT_START, EVENT_DATA, EVENT_FINISHED, EVENT_ERROR };
/* Tells the listeners; size is that of the data, code that of an error. */
void events_tell(http *self, int event, const void *data, DWORD size);

#endif
