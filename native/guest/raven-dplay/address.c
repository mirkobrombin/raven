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
