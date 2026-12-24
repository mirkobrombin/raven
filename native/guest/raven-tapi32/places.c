/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven tapi32 component: countries, where the computer is, and how a number is dialled from there. */
#include "telephony.h"
#include <shellapi.h>

#define COUNTRY(region, id, code, trunk, international, name) {L"" region, id, code, L"" trunk, L"" international, L"" name},
const country countries[] = {
#include "countries.h"
};
const int country_count = ARRAYSIZE(countries);

static const WCHAR locations[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Telephony\\Locations";

const country *find_country(DWORD id)
{
	int index;
	for (index = 0; index < country_count; ++index)
		if (countries[index].id == id)
			return countries + index;
	return NULL;
}

static DWORD read_number(const WCHAR *key, const WCHAR *name, DWORD otherwise)
{
	DWORD value = otherwise, size = sizeof value;
	return RegGetValueW(HKEY_LOCAL_MACHINE, key, name, RRF_RT_REG_DWORD, NULL, &value, &size) ? otherwise : value;
}

void read_location(location *out)
{
	WCHAR key[160], region[9];
	DWORD size, index;
	ZeroMemory(out, sizeof *out);
	if (GetLocaleInfoW(LOCALE_USER_DEFAULT, LOCALE_SISO3166CTRYNAME, region, ARRAYSIZE(region)))
		for (index = 0; index < (DWORD)country_count && !out->where; ++index)
			if (!lstrcmpiW(countries[index].region, region))
				out->where = countries + index;
	if (!out->where)
		out->where = countries;
	lstrcpyW(out->name, L"My Location");
	out->id = read_number(locations, L"CurrentID", 0);
	wsprintfW(key, L"%s\\Location%lu", locations, out->id);
	if (find_country(read_number(key, L"Country", 0)))
		out->where = find_country(read_number(key, L"Country", 0));
	out->pulse = !(read_number(key, L"Flags", 1) & 1);
	size = sizeof out->name;
	RegGetValueW(HKEY_LOCAL_MACHINE, key, L"Name", RRF_RT_REG_SZ, NULL, out->name, &size);
	size = sizeof out->area;
	if (RegGetValueW(HKEY_LOCAL_MACHINE, key, L"AreaCode", RRF_RT_REG_SZ, NULL, out->area, &size))
		*out->area = 0;
}

/* structures with texts behind them */

void *take_room(filler *self, DWORD size, DWORD *offset)
{
	const DWORD at = self->needed;
	*offset = at;
	self->needed += (size + 3) & ~3u;
	return self->needed <= self->room ? self->base + at : NULL;
}

void put_text(filler *self, const WCHAR *text, DWORD *size, DWORD *offset)
{
	void *place;
	*size = self->wide ? (lstrlenW(text) + 1) * sizeof(WCHAR) : (DWORD)WideCharToMultiByte(CP_ACP, 0, text, -1, NULL, 0, NULL, NULL);
	if (!(place = take_room(self, *size, offset)))
		return;
	if (self->wide)
		CopyMemory(place, text, *size);
	else
		WideCharToMultiByte(CP_ACP, 0, text, -1, place, *size, NULL, NULL);
}

/* All the structures begin with their sizes. What did not fit is asked for again by a program that sees that more is needed. */
static LONG begin(filler *self, void *out, DWORD size, BOOL wide)
{
	const DWORD room = out ? *(DWORD *)out : 0;
	if (!out)
		return LINEERR_INVALPOINTER;
	if (room < size)
		return LINEERR_STRUCTURETOOSMALL;
	*self = (filler){out, room, size, wide};
	ZeroMemory(out, size);
	*(DWORD *)out = room;
	return 0;
}
