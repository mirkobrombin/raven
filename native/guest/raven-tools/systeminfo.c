/* systeminfo.exe: SYSTEMINFO [/FO TABLE | LIST | CSV] [/NH], what the machine is and has, from WMI as Windows takes it. */

#define COBJMACROS
#include "tool.h"
#include <initguid.h>
#include <wbemcli.h>

static IWbemServices *services;

/* The first object of a class. */
static IWbemClassObject *first_of(const WCHAR *class)
{
	IEnumWbemClassObject *all;
	IWbemClassObject *one = NULL;
	ULONG got;
	if (FAILED(IWbemServices_CreateInstanceEnum(services, SysAllocString(class), WBEM_FLAG_FORWARD_ONLY | WBEM_FLAG_RETURN_IMMEDIATELY, NULL, &all)))
		return NULL;
	IEnumWbemClassObject_Next(all, WBEM_INFINITE, 1, &one, &got);
	IEnumWbemClassObject_Release(all);
	return one;
}

static const WCHAR *value_of(IWbemClassObject *object, const WCHAR *name)
{
	VARIANT value, text;
	VariantInit(&value);
	VariantInit(&text);
	if (!object || FAILED(IWbemClassObject_Get(object, name, 0, &value, NULL, NULL)) || FAILED(VariantChangeType(&text, &value, 0, VT_BSTR)))
		return L"N/A";
	return text.bstrVal;
}

/* A number of kilobytes or bytes as "16,384 MB". */
static WCHAR *megabytes(const WCHAR *text, ULONGLONG unit)
{
	struct Text made = {0};
	ULONGLONG number;
	if (!read_number(text, &number))
		return copy_of(L"N/A");
	put_number(&made, number * unit / 1048576, TRUE);
	text_put(&made, L" MB");
	return text_take(&made);
}

/* "20240531143000.000000+120" as a date and a time of day. */
static WCHAR *moment(const WCHAR *text)
{
	SYSTEMTIME time = {0};
	WCHAR *const made = allocate(100 * sizeof *made);
	if (length(text) < 14)
		return copy_of(L"N/A");
	WORD values[6];
	static const BYTE places[] = {0, 4, 6, 8, 10, 12, 14};
	for (int index = 0; index < 6; ++index) {
		values[index] = 0;
		for (int at = places[index]; at < places[index + 1]; ++at)
			values[index] = (WORD)(values[index] * 10 + text[at] - L'0');
	}
	time.wYear = values[0];
	time.wMonth = values[1];
	time.wDay = values[2];
	time.wHour = values[3];
	time.wMinute = values[4];
	time.wSecond = values[5];
	GetDateFormatW(LOCALE_USER_DEFAULT, DATE_SHORTDATE, &time, NULL, made, 40);
	lstrcatW(made, L", ");
	GetTimeFormatW(LOCALE_USER_DEFAULT, 0, &time, NULL, made + length(made), 40);
	return made;
}
