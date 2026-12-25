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

int raven_tool_entry(void)
{
	struct Arguments arguments;
	const WCHAR *format = L"LIST";
	BOOL bare = FALSE;
	IWbemLocator *locator;
	struct Text text = {0}, version = {0};
	WCHAR folder[MAX_PATH], system[MAX_PATH], locale[LOCALE_NAME_MAX_LENGTH];
	start_tool();
	read_arguments(&arguments);
	for (DWORD index = 0; index < arguments.count; ++index)
		if (switch_is(arguments.items[index], L"/FO") && index + 1 < arguments.count)
			format = arguments.items[++index];
		else if (switch_is(arguments.items[index], L"/NH"))
			bare = TRUE;
		else {
			say(L"SYSTEMINFO [/FO format] [/NH]\r\n");
			ExitProcess(!switch_is(arguments.items[index], L"/?"));
		}
	CoInitializeEx(NULL, COINIT_MULTITHREADED);
	if (FAILED(CoCreateInstance(&CLSID_WbemLocator, NULL, CLSCTX_INPROC_SERVER, &IID_IWbemLocator, (void **)&locator)) ||
		FAILED(IWbemLocator_ConnectServer(locator, SysAllocString(L"ROOT\\CIMV2"), NULL, NULL, NULL, 0, NULL, NULL, &services))) {
		complain(L"ERROR: The management service did not answer.\r\n");
		ExitProcess(1);
	}
	IWbemClassObject *const windows = first_of(L"Win32_OperatingSystem"), *const computer = first_of(L"Win32_ComputerSystem"), *const processor = first_of(L"Win32_Processor"),
		*const bios = first_of(L"Win32_BIOS");
	GetWindowsDirectoryW(folder, MAX_PATH);
	GetSystemDirectoryW(system, MAX_PATH);
	GetSystemDefaultLocaleName(locale, LOCALE_NAME_MAX_LENGTH);
	text_put(&version, value_of(windows, L"Version"));
	text_put(&version, L" N/A Build ");
	text_put(&version, value_of(windows, L"BuildNumber"));
	const struct {
		const WCHAR *name, *value;
	} rows[] = {{L"Host Name", value_of(computer, L"Name")}, {L"OS Name", value_of(windows, L"Caption")}, {L"OS Version", version.data},
		{L"OS Manufacturer", value_of(windows, L"Manufacturer")}, {L"Registered Owner", value_of(windows, L"RegisteredUser")}, {L"Product ID", value_of(windows, L"SerialNumber")},
		{L"Original Install Date", moment(value_of(windows, L"InstallDate"))}, {L"System Boot Time", moment(value_of(windows, L"LastBootUpTime"))},
		{L"System Manufacturer", value_of(computer, L"Manufacturer")}, {L"System Model", value_of(computer, L"Model")}, {L"System Type", value_of(computer, L"SystemType")},
		{L"Processor(s)", value_of(processor, L"Name")}, {L"BIOS Version", value_of(bios, L"SMBIOSBIOSVersion")}, {L"Windows Directory", folder}, {L"System Directory", system},
		{L"System Locale", locale}, {L"Total Physical Memory", megabytes(value_of(computer, L"TotalPhysicalMemory"), 1)},
		{L"Available Physical Memory", megabytes(value_of(windows, L"FreePhysicalMemory"), 1024)}, {L"Domain", value_of(computer, L"Domain")}};
	const DWORD count = sizeof rows / sizeof rows[0];
	if (equal(format, L"LIST")) {
		text_put(&text, L"\r\n");
		for (DWORD index = 0; index < count; ++index) {
			struct Text name = {0};
			text_put(&name, rows[index].name);
			text_char(&name, L':');
			put_field(&text, name.data, 27, TRUE);
			text_put(&text, rows[index].value);
			text_put(&text, L"\r\n");
			release(name.data);
		}
	} else {
		const BOOL commas = equal(format, L"CSV");
		for (int line = bare; line < 2; ++line) {
			for (DWORD index = 0; index < count; ++index) {
				const WCHAR *const cell = line ? rows[index].value : rows[index].name;
				if (commas) {
					text_put(&text, index ? L",\"" : L"\"");
					text_put(&text, cell);
					text_char(&text, L'"');
				} else {
					put_field(&text, cell, max(length(rows[index].name), length(rows[index].value)) + 1, TRUE);
				}
			}
			text_put(&text, L"\r\n");
		}
	}
	say_text(&text);
	ExitProcess(0);
	return 0;
}
