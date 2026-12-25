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
