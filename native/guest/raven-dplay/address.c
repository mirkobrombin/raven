/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven dplayx component: addresses, which are parts with an identity and a size, and the question where the host is. */
#include "dplay_session.h"

HRESULT walk_address(const void *bytes, DWORD size, LPDPENUMADDRESSCALLBACK each, void *context)
{
	const BYTE *at = bytes;
	DPADDRESS head;
	while (size) {
		if (size < sizeof head)
			return DPERR_INVALIDPARAMS;
		memcpy(&head, at, sizeof head);
		if (head.dwDataSize > size - sizeof head)
			return DPERR_INVALIDPARAMS;
		if (!each(&head.guidDataType, head.dwDataSize, at + sizeof head, context))
			break;
		at += sizeof head + head.dwDataSize;
		size -= sizeof head + head.dwDataSize;
	}
	return DP_OK;
}

HRESULT write_address(const DPCOMPOUNDADDRESSELEMENT *parts, DWORD count, void *out, DWORD *size)
{
	DPADDRESS head = {DPAID_TotalSize, sizeof(DWORD)};
	DWORD whole = sizeof head + sizeof(DWORD), index;
	BYTE *at = out;
	for (index = 0; index < count; ++index)
		whole += sizeof head + parts[index].dwDataSize;
	if (!out || *size < whole) {
		*size = whole;
		return DPERR_BUFFERTOOSMALL;
	}
	*size = whole;
	memcpy(at, &head, sizeof head);
	memcpy(at + sizeof head, &whole, sizeof whole);
	at += sizeof head + sizeof whole;
	for (index = 0; index < count; ++index) {
		head = (DPADDRESS){parts[index].guidDataType, parts[index].dwDataSize};
		memcpy(at, &head, sizeof head);
		memcpy(at + sizeof head, parts[index].lpData, head.dwDataSize);
		at += sizeof head + head.dwDataSize;
	}
	return DP_OK;
}

typedef struct {
	GUID provider;
	WCHAR *place;
	WORD port;
	BOOL named;
} address_parts;

static BOOL CALLBACK read_part(REFGUID type, DWORD size, LPCVOID bytes, LPVOID context)
{
	address_parts *const self = context;
	if (same(type, &DPAID_ServiceProvider) && size >= sizeof(GUID))
		memcpy(&self->provider, bytes, sizeof(GUID));
	else if (same(type, &DPAID_INet)) {
		const int count = MultiByteToWideChar(CP_ACP, 0, bytes, size, self->place, 255);
		self->place[count] = 0;
		self->named = TRUE;
	} else if (same(type, &DPAID_INetW)) {
		const DWORD count = min(size / sizeof(WCHAR), 255);
		memcpy(self->place, bytes, count * sizeof(WCHAR));
		self->place[count] = 0;
		self->named = TRUE;
	} else if (same(type, &DPAID_INetPort) && size >= sizeof(WORD))
		memcpy(&self->port, bytes, sizeof(WORD));
	return TRUE;
}

HRESULT read_address(const void *bytes, GUID *provider, WCHAR place[256], WORD *port, BOOL *named)
{
	address_parts parts = {.place = place};
	DPADDRESS head;
	DWORD size;
	HRESULT status;
	*place = 0;
	memcpy(&head, bytes, sizeof head);
	if (!same(&head.guidDataType, &DPAID_TotalSize) || head.dwDataSize != sizeof size)
		return DPERR_INVALIDPARAMS;
	memcpy(&size, (const BYTE *)bytes + sizeof head, sizeof size);
	status = walk_address(bytes, size, read_part, &parts);
	*provider = parts.provider;
	*port = parts.port;
	*named = parts.named;
	return status;
}

HRESULT use_address(session *self, const void *bytes)
{
	WCHAR place[256];
	GUID provider;
	BOOL named;
	WORD port;
	HRESULT status = read_address(bytes, &provider, place, &port, &named);
	if (FAILED(status))
		return status;
	if (!same(&provider, &DPSPGUID_TCPIP))
		return DPERR_UNAVAILABLE;
	EnterCriticalSection(&self->lock);
	if (self->open)
		status = DPERR_ALREADYINITIALIZED;
	else {
		lstrcpyW(self->place, place);
		self->port = port;
		self->asks = !named;
		self->ready = TRUE;
	}
	LeaveCriticalSection(&self->lock);
	return status;
}

/* ---- the question to the player ---- */

enum { TEXT = 100, PLACE = 101 };

static INT_PTR CALLBACK place_dialog(HWND window, UINT message, WPARAM first, LPARAM last)
{
	switch (message) {
	case WM_INITDIALOG:
		SetWindowLongPtrW(window, DWLP_USER, last);
		SendDlgItemMessageW(window, PLACE, EM_LIMITTEXT, 255, 0);
		SetFocus(GetDlgItem(window, PLACE));
		return FALSE;
	case WM_COMMAND:
		if (LOWORD(first) == IDOK)
			GetDlgItemTextW(window, PLACE, (WCHAR *)GetWindowLongPtrW(window, DWLP_USER), 256);
		if (LOWORD(first) == IDOK || LOWORD(first) == IDCANCEL)
			EndDialog(window, LOWORD(first));
		return TRUE;
	}
	return FALSE;
}

static WORD *add_words(WORD *at, const WCHAR *text)
{
	const int count = lstrlenW(text) + 1;
	memcpy(at, text, count * sizeof *at);
	return at + count;
}

static WORD *add_item(WORD *at, DWORD style, short x, short y, short width, short height, WORD id, WORD kind, const WCHAR *text)
{
	const DLGITEMTEMPLATE item = {style | WS_CHILD | WS_VISIBLE, 0, x, y, width, height, id};
	at = (WORD *)(((UINT_PTR)at + 3) & ~(UINT_PTR)3);
	memcpy(at, &item, sizeof item);
	at += sizeof item / sizeof *at;
	*at++ = 0xffff;
	*at++ = kind;
	at = add_words(at, text);
	*at++ = 0;
	return at;
}

HRESULT ask_place(session *self)
{
	enum { BUTTON = 0x80, EDIT = 0x81, LABEL = 0x82 };
	const DLGTEMPLATE look = {WS_POPUP | WS_CAPTION | WS_SYSMENU | DS_MODALFRAME | DS_SETFONT | DS_CENTER, 0, 4, 0, 0, 220, 92};
	DWORD room[256] = {0};
	WORD *at = (WORD *)room;
	WCHAR place[256] = {0};
	memcpy(at, &look, sizeof look);
	at += sizeof look / sizeof *at;
	*at++ = 0;
	*at++ = 0;
	at = add_words(at, L"Find a session");
	*at++ = 8;
	at = add_words(at, L"MS Shell Dlg");
	at = add_item(at, SS_LEFT, 8, 8, 204, 28, TEXT, LABEL, L"Name or IP address of the computer that hosts the session. Leave it empty to look on the local network.");
	at = add_item(at, WS_BORDER | WS_TABSTOP | ES_AUTOHSCROLL, 8, 42, 204, 13, PLACE, EDIT, L"");
	at = add_item(at, WS_TABSTOP | BS_DEFPUSHBUTTON, 108, 70, 50, 14, IDOK, BUTTON, L"OK");
	add_item(at, WS_TABSTOP | BS_PUSHBUTTON, 162, 70, 50, 14, IDCANCEL, BUTTON, L"Cancel");
	if (DialogBoxIndirectParamW(GetModuleHandleW(NULL), (const DLGTEMPLATE *)room, GetActiveWindow(), place_dialog, (LPARAM)place) != IDOK)
		return DPERR_USERCANCEL;
	EnterCriticalSection(&self->lock);
	lstrcpyW(self->place, place);
	self->asks = FALSE;
	LeaveCriticalSection(&self->lock);
	return DP_OK;
}
