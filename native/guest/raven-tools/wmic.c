/* wmic.exe: WMIC [/switches] alias [WHERE condition] [GET properties [/VALUE | /FORMAT:LIST | CSV]] and WMIC PATH class ..., and PROCESS CALL CREATE, over
   the objects of WMI. */

#define COBJMACROS
#include "tool.h"
#include <initguid.h>
#include <wbemcli.h>

static const struct {
	const WCHAR *alias, *class;
} aliases[] = {{L"OS", L"Win32_OperatingSystem"}, {L"CPU", L"Win32_Processor"}, {L"COMPUTERSYSTEM", L"Win32_ComputerSystem"}, {L"CSPRODUCT", L"Win32_ComputerSystemProduct"},
	{L"PROCESS", L"Win32_Process"}, {L"BIOS", L"Win32_BIOS"}, {L"BASEBOARD", L"Win32_BaseBoard"}, {L"DISKDRIVE", L"Win32_DiskDrive"},
	{L"LOGICALDISK", L"Win32_LogicalDisk"}, {L"SERVICE", L"Win32_Service"}, {L"NIC", L"Win32_NetworkAdapter"}, {L"NICCONFIG", L"Win32_NetworkAdapterConfiguration"},
	{L"MEMORYCHIP", L"Win32_PhysicalMemory"}, {L"PRODUCT", L"Win32_Product"}, {L"QFE", L"Win32_QuickFixEngineering"}, {L"USERACCOUNT", L"Win32_UserAccount"},
	{L"DATAFILE", L"CIM_DataFile"}, {L"PRINTER", L"Win32_Printer"}, {L"SOUNDDEV", L"Win32_SoundDevice"}, {L"STARTUP", L"Win32_StartupCommand"},
	{L"TIMEZONE", L"Win32_TimeZone"}, {L"VOLUME", L"Win32_Volume"}, {L"DESKTOPMONITOR", L"Win32_DesktopMonitor"}, {L"ENVIRONMENT", L"Win32_Environment"}};

static IWbemServices *services;

static void __attribute__((noreturn)) fail(const WCHAR *message)
{
	complain(message);
	complain(L"\r\n");
	ExitProcess(1);
	__builtin_unreachable();
}

static void open_services(void)
{
	IWbemLocator *locator;
	if (FAILED(CoCreateInstance(&CLSID_WbemLocator, NULL, CLSCTX_INPROC_SERVER, &IID_IWbemLocator, (void **)&locator)) ||
		FAILED(IWbemLocator_ConnectServer(locator, SysAllocString(L"ROOT\\CIMV2"), NULL, NULL, NULL, 0, NULL, NULL, &services)))
		fail(L"ERROR:\r\nDescription = The management service did not answer.");
}

static void put_value(struct Text *text, VARIANT *value)
{
	VARIANT made;
	if (V_ISARRAY(value)) {
		LONG low = 0, high = -1;
		SAFEARRAY *const all = value->parray;
		SafeArrayGetLBound(all, 1, &low);
		SafeArrayGetUBound(all, 1, &high);
		text_char(text, L'{');
		for (LONG at = low; at <= high; ++at) {
			VARIANT one;
			VariantInit(&one);
			one.vt = value->vt & ~VT_ARRAY;
			if (one.vt == VT_VARIANT)
				SafeArrayGetElement(all, &at, &one);
			else
				SafeArrayGetElement(all, &at, &one.byref);
			text_put(text, at > low ? L"," : L"");
			put_value(text, &one);
			VariantClear(&one);
		}
		text_char(text, L'}');
		return;
	}
	if (value->vt == VT_NULL || value->vt == VT_EMPTY)
		return;
	if (value->vt == VT_BOOL) {
		text_put(text, value->boolVal ? L"TRUE" : L"FALSE");
		return;
	}
	VariantInit(&made);
	if (SUCCEEDED(VariantChangeType(&made, value, 0, VT_BSTR)))
		text_put(text, made.bstrVal);
	VariantClear(&made);
}

/* "Caption, Version" as a list, every name standing alone. */
static WCHAR **names_of(const WCHAR *given, DWORD *count)
{
	WCHAR **const made = allocate(128 * sizeof *made);
	*count = 0;
	while (*given && *count < 128) {
		DWORD size = 0;
		while (*given == L',' || blank(*given))
			++given;
		while (given[size] && given[size] != L',' && !blank(given[size]))
			++size;
		if (size)
			made[(*count)++] = duplicate(given, size);
		given += size;
	}
	return made;
}

/* The names of a class in the order of the alphabet, as WMIC shows them when it is asked for all. */
static WCHAR **all_names(IWbemClassObject *object, DWORD *count)
{
	WCHAR **const made = allocate(256 * sizeof *made);
	BSTR name;
	*count = 0;
	IWbemClassObject_BeginEnumeration(object, WBEM_FLAG_NONSYSTEM_ONLY);
	while (*count < 256 && IWbemClassObject_Next(object, 0, &name, NULL, NULL, NULL) == S_OK) {
		DWORD at = (*count)++;
		for (; at && compare_folded(made[at - 1], name) > 0; --at)
			made[at] = made[at - 1];
		made[at] = name;
	}
	IWbemClassObject_EndEnumeration(object);
	return made;
}

/* Columns as wide as their longest value, with the names at their heads. */
static void put_table(struct Text *text, WCHAR ***rows, DWORD row_count, WCHAR **names, DWORD count)
{
	DWORD *const widths = allocate((count + 1) * sizeof *widths);
	for (DWORD column = 0; column < count; ++column) {
		widths[column] = length(names[column]);
		for (DWORD row = 0; row < row_count; ++row)
			widths[column] = max(widths[column], length(rows[row][column]));
	}
	for (DWORD row = 0; row <= row_count; ++row) {
		for (DWORD column = 0; column < count; ++column)
			put_field(text, row ? rows[row - 1][column] : names[column], widths[column] + 2, TRUE);
		text_put(text, L"\r\n");
	}
	text_put(text, L"\r\n");
}

static void put_list(struct Text *text, WCHAR ***rows, DWORD row_count, WCHAR **names, DWORD count)
{
	for (DWORD row = 0; row < row_count; ++row) {
		text_put(text, L"\r\n\r\n");
		for (DWORD column = 0; column < count; ++column) {
			text_put(text, names[column]);
			text_char(text, L'=');
			text_put(text, rows[row][column]);
			text_put(text, L"\r\n");
		}
	}
	text_put(text, L"\r\n\r\n");
}

static void put_commas(struct Text *text, WCHAR ***rows, DWORD row_count, WCHAR **names, DWORD count)
{
	WCHAR machine[MAX_COMPUTERNAME_LENGTH + 1] = L"";
	DWORD size = sizeof machine / sizeof machine[0];
	GetComputerNameW(machine, &size);
	text_put(text, L"\r\n");
	for (DWORD row = 0; row <= row_count; ++row) {
		text_put(text, row ? machine : L"Node");
		for (DWORD column = 0; column < count; ++column) {
			text_char(text, L',');
			text_put(text, row ? rows[row - 1][column] : names[column]);
		}
		text_put(text, L"\r\n");
	}
}
