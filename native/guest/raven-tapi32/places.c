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

static LONG finish(const filler *self, DWORD size)
{
	DWORD *const sizes = (DWORD *)self->base;
	const BOOL whole = self->needed <= self->room;
	sizes[1] = self->needed;
	sizes[2] = whole ? self->needed : size;
	if (!whole)
		ZeroMemory(sizes + 3, size - 3 * sizeof *sizes);
	return 0;
}

/* The rules by which numbers of a country are dialled there: E is the calling code, F the area code and G the number. */
static void put_rules(filler *self, const country *of, DWORD *fields)
{
	WCHAR rule[16];
	put_text(self, *of->trunk ? L"G" : L"FG", fields, fields + 1);
	wsprintfW(rule, L"%sFG", of->trunk);
	put_text(self, rule, fields + 2, fields + 3);
	wsprintfW(rule, L"%sEFG", of->international);
	put_text(self, rule, fields + 4, fields + 5);
}

static LONG get_country(DWORD id, DWORD version, LINECOUNTRYLIST *out, BOOL wide)
{
	const country *const one = id ? find_country(id) : NULL;
	const int count = id ? 1 : country_count;
	LINECOUNTRYENTRY *entries, unseen;
	filler made;
	LONG result;
	int index;
	if (id && !one)
		return LINEERR_INVALCOUNTRYCODE;
	if ((result = begin(&made, out, sizeof *out, wide)))
		return result;
	out->dwNumCountries = count;
	out->dwCountryListSize = count * sizeof *entries;
	entries = take_room(&made, count * sizeof *entries, &out->dwCountryListOffset);
	for (index = 0; index < count; ++index) {
		const country *const of = one ? one : countries + index;
		LINECOUNTRYENTRY *const entry = entries ? entries + index : &unseen;
		entry->dwCountryID = of->id;
		entry->dwCountryCode = of->code;
		entry->dwNextCountryID = of + 1 < countries + country_count ? of[1].id : 0;
		put_text(&made, of->name, &entry->dwCountryNameSize, &entry->dwCountryNameOffset);
		put_rules(&made, of, &entry->dwSameAreaRuleSize);
	}
	return finish(&made, sizeof *out);
}

LONG WINAPI lineGetCountryW(DWORD id, DWORD version, LINECOUNTRYLIST *out) { return get_country(id, version, out, TRUE); }

LONG WINAPI lineGetCountryA(DWORD id, DWORD version, LINECOUNTRYLIST *out) { return get_country(id, version, out, FALSE); }

/* The one location, and the calling card that stands for none. Before TAPI 1.4 a location had fewer fields. */
static LONG get_caps(DWORD version, LINETRANSLATECAPS *out, BOOL wide)
{
	const DWORD size = version >= 0x00010004 ? sizeof(LINELOCATIONENTRY) : FIELD_OFFSET(LINELOCATIONENTRY, dwLocalAccessCodeSize);
	const DWORD card_size = version >= 0x00010004 ? sizeof(LINECARDENTRY) : FIELD_OFFSET(LINECARDENTRY, dwCardNumberDigits);
	LINELOCATIONENTRY place = {0};
	LINECARDENTRY card = {0};
	location here;
	filler made;
	void *entry, *card_entry;
	LONG result = begin(&made, out, sizeof *out, wide);
	if (result)
		return result;
	read_location(&here);
	out->dwNumLocations = out->dwNumCards = 1;
	out->dwLocationListSize = size;
	out->dwCardListSize = card_size;
	out->dwCurrentLocationID = here.id;
	entry = take_room(&made, size, &out->dwLocationListOffset);
	card_entry = take_room(&made, card_size, &out->dwCardListOffset);
	place.dwPermanentLocationID = here.id;
	place.dwCountryCode = here.where->code;
	place.dwCountryID = here.where->id;
	place.dwOptions = here.pulse ? LINELOCATIONOPTION_PULSEDIAL : 0;
	put_text(&made, here.name, &place.dwLocationNameSize, &place.dwLocationNameOffset);
	put_text(&made, here.area, &place.dwCityCodeSize, &place.dwCityCodeOffset);
	put_text(&made, L"None (Direct Dial)", &card.dwCardNameSize, &card.dwCardNameOffset);
	if (version >= 0x00010004) {
		put_text(&made, L"", &place.dwLocalAccessCodeSize, &place.dwLocalAccessCodeOffset);
		put_text(&made, L"", &place.dwLongDistanceAccessCodeSize, &place.dwLongDistanceAccessCodeOffset);
		put_text(&made, L"", &place.dwTollPrefixListSize, &place.dwTollPrefixListOffset);
		put_text(&made, L"", &place.dwCancelCallWaitingSize, &place.dwCancelCallWaitingOffset);
		put_text(&made, L"", &card.dwSameAreaRuleSize, &card.dwSameAreaRuleOffset);
		put_text(&made, L"", &card.dwLongDistanceRuleSize, &card.dwLongDistanceRuleOffset);
		put_text(&made, L"", &card.dwInternationalRuleSize, &card.dwInternationalRuleOffset);
		card.dwOptions = LINECARDOPTION_PREDEFINED;
	}
	if (entry)
		CopyMemory(entry, &place, size);
	if (card_entry)
		CopyMemory(card_entry, &card, card_size);
	return finish(&made, sizeof *out);
}

/* A program may ask before it starts telephony, and gives no application then. */
static LONG may_ask(HLINEAPP handle) { return handle && !knows_application((DWORD)(ULONG_PTR)handle, FALSE) ? LINEERR_INVALAPPHANDLE : 0; }

LONG WINAPI lineGetTranslateCapsW(HLINEAPP handle, DWORD version, LINETRANSLATECAPS *out)
{
	const LONG refused = may_ask(handle);
	return refused ? refused : get_caps(version, out, TRUE);
}

LONG WINAPI lineGetTranslateCapsA(HLINEAPP handle, DWORD version, LINETRANSLATECAPS *out)
{
	const LONG refused = may_ask(handle);
	return refused ? refused : get_caps(version, out, FALSE);
}

LONG WINAPI lineSetCurrentLocation(HLINEAPP handle, DWORD id)
{
	const LONG refused = may_ask(handle);
	location here;
	WCHAR key[160];
	if (refused)
		return refused;
	read_location(&here);
	wsprintfW(key, L"%s\\Location%lu", locations, id);
	if (id != here.id && !find_country(read_number(key, L"Country", 0)))
		return LINEERR_INVALLOCATION;
	return RegSetKeyValueW(HKEY_LOCAL_MACHINE, locations, L"CurrentID", REG_DWORD, &id, sizeof id) ? LINEERR_OPERATIONFAILED : 0;
}

/* The parts of a number in canonical form, "+39 (06) 1234-567 | ISDN ^ name", as digits. */
typedef struct {
	DWORD code;
	WCHAR area[32], number[64];
} parts;

static BOOL take_apart(const WCHAR *text, parts *out)
{
	int count = 0;
	ZeroMemory(out, sizeof *out);
	if (*text++ != '+')
		return FALSE;
	for (; *text >= '0' && *text <= '9'; ++text)
		out->code = out->code * 10 + (*text - '0');
	while (*text == ' ')
		++text;
	if (*text == '(') {
		for (++text; *text && *text != ')'; ++text)
			if (*text >= '0' && *text <= '9' && count < 31)
				out->area[count++] = *text;
		if (!*text)
			return FALSE;
		++text;
	}
	for (count = 0; *text && *text != '|' && *text != '^' && *text != '\r'; ++text)
		if (((*text >= '0' && *text <= '9') || *text == '*' || *text == '#' || *text == ',') && count < 63)
			out->number[count++] = *text;
	return out->code && count;
}

static LONG translate(DWORD version, const WCHAR *text, DWORD options, LINETRANSLATEOUTPUT *out, BOOL wide)
{
	const WCHAR *code = L"";
	WCHAR dialled[200], shown[200], abroad[24];
	location here;
	parts number;
	filler made;
	LONG result;
	int length = 0;
	if (!text)
		return LINEERR_INVALPOINTER;
	if ((result = begin(&made, out, sizeof *out, wide)))
		return result;
	read_location(&here);
	out->dwCurrentCountry = here.where->id;
	if (take_apart(text, &number)) {
		const BOOL same_area = !lstrcmpW(number.area, here.area);
		int index;
		out->dwTranslateResults = LINETRANSLATERESULT_CANONICAL;
		if (number.code != here.where->code) {
			out->dwTranslateResults |= LINETRANSLATERESULT_INTERNATIONAL;
			wsprintfW(abroad, L"%s%lu", here.where->international, number.code);
			code = abroad;
			for (index = 0; index < country_count && !out->dwDestCountry; ++index)
				if (countries[index].code == number.code)
					out->dwDestCountry = countries[index].id;
		} else {
			const BOOL local = (options & LINETRANSLATEOPTION_FORCELOCAL) || (same_area && !(options & LINETRANSLATEOPTION_FORCELD));
			out->dwDestCountry = here.where->id;
			out->dwTranslateResults |= local ? LINETRANSLATERESULT_LOCAL : LINETRANSLATERESULT_LONGDISTANCE;
			/* Where nothing goes before an area code, it is part of every number. */
			if (local && *here.where->trunk)
				*number.area = 0;
			else if (*number.area)
				code = here.where->trunk;
		}
		wsprintfW(shown, L"%s%s%s%s%s", code, *code ? L" " : L"", number.area, *number.area ? L" " : L"", number.number);
		wsprintfW(dialled, L"%s%s%s%s", here.pulse ? L"P" : L"T", code, number.area, number.number);
	} else {
		/* A number that is ready to be dialled ends where its notes begin. */
		while (text[length] && text[length] != '|' && text[length] != '^' && text[length] != '\r' && length < 190)
			++length;
		lstrcpynW(shown, text, length + 1);
		wsprintfW(dialled, L"%s%s", here.pulse ? L"P" : L"T", shown);
		out->dwDestCountry = here.where->id;
		out->dwTranslateResults = LINETRANSLATERESULT_NOTRANSLATION;
	}
	put_text(&made, dialled, &out->dwDialableStringSize, &out->dwDialableStringOffset);
	put_text(&made, shown, &out->dwDisplayableStringSize, &out->dwDisplayableStringOffset);
	return finish(&made, sizeof *out);
}

LONG WINAPI lineTranslateAddressW(HLINEAPP handle, DWORD device, DWORD version, LPCWSTR text, DWORD card, DWORD options, LINETRANSLATEOUTPUT *out)
{
	const LONG refused = may_ask(handle);
	return refused ? refused : translate(version, text, options, out, TRUE);
}

LONG WINAPI lineTranslateAddressA(HLINEAPP handle, DWORD device, DWORD version, LPCSTR text, DWORD card, DWORD options, LINETRANSLATEOUTPUT *out)
{
	const LONG refused = may_ask(handle);
	WCHAR wide[256];
	if (refused)
		return refused;
	if (!text)
		return LINEERR_INVALPOINTER;
	if (!MultiByteToWideChar(CP_ACP, 0, text, -1, wide, ARRAYSIZE(wide)))
		return LINEERR_INVALADDRESS;
	return translate(version, wide, options, out, FALSE);
}

/* assisted telephony */

LONG WINAPI tapiGetLocationInfoW(LPWSTR code, LPWSTR area)
{
	location here;
	if (!code || !area)
		return TAPIERR_INVALPOINTER;
	read_location(&here);
	/* Both have room for eight characters. */
	wsprintfW(code, L"%lu", here.where->code);
	lstrcpynW(area, here.area, 8);
	return 0;
}

LONG WINAPI tapiGetLocationInfoA(LPSTR code, LPSTR area)
{
	WCHAR wide_code[16], wide_area[16];
	if (!code || !area)
		return TAPIERR_INVALPOINTER;
	tapiGetLocationInfoW(wide_code, wide_area);
	WideCharToMultiByte(CP_ACP, 0, wide_code, -1, code, 8, NULL, NULL);
	WideCharToMultiByte(CP_ACP, 0, wide_area, -1, area, 8, NULL, NULL);
	return 0;
}

/* The telephone program of the host makes the call, if there is one. */
LONG WINAPI tapiRequestMakeCallW(LPCWSTR number, LPCWSTR application, LPCWSTR party, LPCWSTR comment)
{
	WCHAR address[TAPIMAXDESTADDRESSSIZE + 8];
	int length = 4;
	if (!number || !*number || lstrlenW(number) >= TAPIMAXDESTADDRESSSIZE)
		return TAPIERR_INVALDESTADDRESS;
	lstrcpyW(address, L"tel:");
	for (; *number && *number != '|' && *number != '^'; ++number)
		if ((*number >= '0' && *number <= '9') || *number == '*' || (*number == '+' && length == 4)) {
			address[length++] = *number;
		} else if (*number == '#') {
			lstrcpyW(address + length, L"%23");
			length += 3;
			if (length > TAPIMAXDESTADDRESSSIZE)
				return TAPIERR_INVALDESTADDRESS;
		}
	address[length] = 0;
	if (length == 4)
		return TAPIERR_INVALDESTADDRESS;
	return (INT_PTR)ShellExecuteW(NULL, L"open", address, NULL, NULL, SW_SHOWNORMAL) > 32 ? 0 : TAPIERR_NOREQUESTRECIPIENT;
}

LONG WINAPI tapiRequestMakeCallA(LPCSTR number, LPCSTR application, LPCSTR party, LPCSTR comment)
{
	WCHAR wide[TAPIMAXDESTADDRESSSIZE];
	if (!number || !MultiByteToWideChar(CP_ACP, 0, number, -1, wide, ARRAYSIZE(wide)))
		return TAPIERR_INVALDESTADDRESS;
	return tapiRequestMakeCallW(wide, NULL, NULL, NULL);
}
