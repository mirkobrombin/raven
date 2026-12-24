/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven dpnet component: the settings that a lobby gives a program for its session, as they travel between the two. They have no pointers in them,
 * since the lobby and the program may be of different widths. */
#include "lobby.h"

/* The places in a message. Each text, piece of data and address is named by two numbers. */
enum { AT_FLAGS = 4, AT_SESSION_FLAGS = 8, AT_MOST = 12, AT_PLAYERS = 16, AT_INSTANCE = 20, AT_APPLICATION = 36, AT_NAME = 52, AT_PASSWORD = 60,
	AT_RESERVED = 68, AT_HOST = 76, AT_PLAYER = 84, AT_DATA = 92, AT_DEVICES = 100, AT_DEVICE = 104 };

static void fill_address(letter *what, DWORD hole, IDirectPlay8Address *from)
{
	DWORD size = 0;
	char *url;
	if (!from || IDirectPlay8Address_GetURLA(from, NULL, &size) != DPNERR_BUFFERTOOSMALL || !(url = make_room(size)))
		return;
	if (SUCCEEDED(IDirectPlay8Address_GetURLA(from, url, &size)))
		fill_hole(what, hole, url, size);
	give_back(url);
}

void put_settings(letter *what, const DPL_CONNECTION_SETTINGS *settings, const void *data, DWORD size)
{
	static const DPL_CONNECTION_SETTINGS nothing;
	const DPL_CONNECTION_SETTINGS *const from = settings ? settings : &nothing;
	const DPN_APPLICATION_DESC *const about = &from->dpnAppDesc;
	const DWORD devices = from->ppdp8DeviceAddresses ? from->cNumDeviceAddresses : 0;
	DWORD index;
	put_number(what, from->dwFlags);
	put_number(what, about->dwFlags);
	put_number(what, about->dwMaxPlayers);
	put_number(what, about->dwCurrentPlayers);
	put(what, &about->guidInstance, sizeof(GUID));
	put(what, &about->guidApplication, sizeof(GUID));
	for (index = 0; index < 6; ++index)
		put_hole(what);
	put_number(what, devices);
	for (index = 0; index < devices; ++index)
		put_hole(what);
	fill_hole(what, AT_NAME, about->pwszSessionName, text_size(about->pwszSessionName));
	fill_hole(what, AT_PASSWORD, about->pwszPassword, text_size(about->pwszPassword));
	fill_hole(what, AT_RESERVED, about->pvApplicationReservedData, about->pvApplicationReservedData ? about->dwApplicationReservedDataSize : 0);
	fill_address(what, AT_HOST, from->pdp8HostAddress);
	fill_hole(what, AT_PLAYER, from->pwszPlayerName, text_size(from->pwszPlayerName));
	fill_hole(what, AT_DATA, data, data ? size : 0);
	for (index = 0; index < devices; ++index)
		fill_address(what, AT_DEVICE + index * 8, from->ppdp8DeviceAddresses[index]);
}

static IDirectPlay8Address *read_device(const view *from, DWORD at)
{
	IDirectPlay8Address *made = NULL;
	const BYTE *url;
	DWORD size;
	if (!piece_at(from, at, &url, &size) || !size || url[size - 1] || FAILED(make_address(&IID_IDirectPlay8Address, (void **)&made)))
		return NULL;
	if (FAILED(IDirectPlay8Address_BuildFromURLA(made, (char *)url))) {
		IDirectPlay8Address_Release(made);
		return NULL;
	}
	return made;
}

HRESULT show_settings(const view *from, DPL_CONNECTION_SETTINGS *out, DWORD *size)
{
	static const DWORD places[] = {AT_NAME, AT_PASSWORD, AT_PLAYER, AT_RESERVED};
	const DWORD devices = number_at(from, AT_DEVICES);
	const BYTE *pieces[4];
	DWORD sizes[4], needed, index;
	void *shown[4];
	BYTE *at;
	BOOL fits;
	if (from->size < AT_DEVICE || devices > (from->size - AT_DEVICE) / 8)
		return DPNERR_GENERIC;
	needed = sizeof *out + devices * sizeof(void *);
	for (index = 0; index < 4; ++index) {
		if (!piece_at(from, places[index], &pieces[index], &sizes[index]))
			return DPNERR_GENERIC;
		needed += (sizes[index] + 7) & ~7u;
	}
	fits = *size >= needed;
	*size = needed;
	if (!fits)
		return DPNERR_BUFFERTOOSMALL;
	at = (BYTE *)((IDirectPlay8Address **)(out + 1) + devices);
	for (index = 0; index < 4; ++index) {
		shown[index] = sizes[index] ? memcpy(at, pieces[index], sizes[index]) : NULL;
		at += (sizes[index] + 7) & ~7u;
	}
	*out = (DPL_CONNECTION_SETTINGS){.dwSize = sizeof *out, .dwFlags = number_at(from, AT_FLAGS), .pdp8HostAddress = read_device(from, AT_HOST),
		.ppdp8DeviceAddresses = devices ? (IDirectPlay8Address **)(out + 1) : NULL, .cNumDeviceAddresses = devices, .pwszPlayerName = shown[2]};
	out->dpnAppDesc = (DPN_APPLICATION_DESC){.dwSize = sizeof out->dpnAppDesc, .dwFlags = number_at(from, AT_SESSION_FLAGS),
		.dwMaxPlayers = number_at(from, AT_MOST), .dwCurrentPlayers = number_at(from, AT_PLAYERS), .pwszSessionName = shown[0], .pwszPassword = shown[1],
		.pvApplicationReservedData = shown[3], .dwApplicationReservedDataSize = sizes[3]};
	memcpy(&out->dpnAppDesc.guidInstance, from->bytes + AT_INSTANCE, sizeof(GUID));
	memcpy(&out->dpnAppDesc.guidApplication, from->bytes + AT_APPLICATION, sizeof(GUID));
	for (index = 0; index < devices; ++index)
		out->ppdp8DeviceAddresses[index] = read_device(from, AT_DEVICE + index * 8);
	return DPN_OK;
}

void drop_addresses(DPL_CONNECTION_SETTINGS *self)
{
	DWORD index;
	if (self->pdp8HostAddress)
		IDirectPlay8Address_Release(self->pdp8HostAddress);
	for (index = 0; index < self->cNumDeviceAddresses; ++index)
		if (self->ppdp8DeviceAddresses[index])
			IDirectPlay8Address_Release(self->ppdp8DeviceAddresses[index]);
}

void data_beside(const view *from, const BYTE **data, DWORD *size)
{
	if (!piece_at(from, AT_DATA, data, size))
		*size = 0;
}
