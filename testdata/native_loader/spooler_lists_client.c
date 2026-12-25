/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 *
 * What winspool.drv lists beside the printers, the values a program keeps with a printer, and forms of its own. */
#include <windows.h>
#include <winspool.h>
#include "measured_lines.h"
#include "spooler_lists_answers.inc"

static HANDLE printer;
static WCHAR printer_name[128];

typedef BOOL (WINAPI *list_call)(LPWSTR, LPWSTR, DWORD, LPBYTE, DWORD, LPDWORD, LPDWORD);

/* Names of a machine differ, so only what every one has is written. */
static BOOL has(const void *records, DWORD count, SIZE_T size, SIZE_T at, const WCHAR *wanted)
{
	for (DWORD index = 0; index < count; ++index)
		if (!lstrcmpiW(*(WCHAR *const *)((const BYTE *)records + index * size + at), wanted))
			return TRUE;
	return FALSE;
}

static void *listed(const char *name, int call, DWORD level, DWORD *count)
{
	DWORD needed = 0, again = 0;
	BOOL done = FALSE;
	void *room = NULL;
	for (int round = 0; round < 2; ++round) {
		*count = 7;
		SetLastError(0);
		switch (call) {
		case 0: done = EnumPortsW(NULL, level, room, needed, &again, count); break;
		case 1: done = EnumMonitorsW(NULL, level, room, needed, &again, count); break;
		case 2: done = EnumPrintProcessorsW(NULL, NULL, level, room, needed, &again, count); break;
		case 3: done = EnumPrintProcessorDatatypesW(NULL, (LPWSTR)L"winprint", level, room, needed, &again, count); break;
		case 4: done = EnumPrinterDriversW(NULL, NULL, level, room, needed, &again, count); break;
		}
		note("%s %u: %d error %u some %d", name, level, done, done ? 0 : GetLastError(), again != 0);
		note(" count %d\n", done ? *count != 0 : (int)*count);
		if (done || GetLastError() != ERROR_INSUFFICIENT_BUFFER)
			break;
		needed = again;
		room = LocalAlloc(LPTR, needed);
	}
	if (!done)
		*count = 0;
	return room;
}

static void lists(void)
{
	DWORD count, needed = 0;
	void *all = listed("ports", 0, 1, &count);
	note("  file %d com %d lpt %d\n", has(all, count, sizeof(PORT_INFO_1W), 0, L"FILE:"), has(all, count, sizeof(PORT_INFO_1W), 0, L"COM1:"), has(all, count, sizeof(PORT_INFO_1W), 0, L"LPT1:"));
	all = listed("ports", 0, 2, &count);
	for (DWORD index = 0; index < count; ++index) {
		const PORT_INFO_2W *port = (PORT_INFO_2W *)all + index;
		if (!lstrcmpW(port->pPortName, L"FILE:"))
			note("  [%S] [%S] %x %u\n", port->pMonitorName, port->pDescription, port->fPortType, port->Reserved);
	}
	listed("ports", 0, 3, &count);
	all = listed("monitors", 1, 1, &count);
	note("  local %d\n", has(all, count, sizeof(MONITOR_INFO_1W), 0, L"Local Port"));
	all = listed("monitors", 1, 2, &count);
	for (DWORD index = 0; index < count; ++index) {
		const MONITOR_INFO_2W *monitor = (MONITOR_INFO_2W *)all + index;
		if (!lstrcmpW(monitor->pName, L"Local Port"))
			note("  [%S] [%S]\n", monitor->pEnvironment, monitor->pDLLName);
	}
	listed("monitors", 1, 3, &count);
	all = listed("processors", 2, 1, &count);
	note("  winprint %d\n", has(all, count, sizeof(PRINTPROCESSOR_INFO_1W), 0, L"winprint"));
	listed("processors", 2, 2, &count);
	all = listed("types", 3, 1, &count);
	for (DWORD index = 0; index < count; ++index)
		note("  [%S]", ((DATATYPES_INFO_1W *)all)[index].pName);
	note("\n");
	listed("types", 3, 2, &count);
	for (DWORD level = 1; level < 4; ++level)
		listed("drivers", 4, level, &count);
	listed("drivers", 4, 7, &count);
	SetLastError(0);
	BOOL done = EnumPrintProcessorDatatypesW(NULL, (LPWSTR)L"no such", 1, NULL, 0, &needed, &count);
	note("no processor %d %u\n", done, GetLastError());
	SetLastError(0);
	done = EnumPortsW((LPWSTR)L"\\\\no-such-host", 1, NULL, 0, &needed, &count);
	note("other machine %d\n", done);
}

static void folders(void)
{
	WCHAR text[MAX_PATH] = L"";
	char narrow[MAX_PATH] = "";
	static const WCHAR *const kinds[] = {NULL, L"Windows x64", L"Windows NT x86", L"Windows 4.0", L"no such"};
	DWORD needed = 0;
	for (int index = 0; index < (int)ARRAYSIZE(kinds); ++index) {
		*text = 0;
		SetLastError(0);
		BOOL done = GetPrinterDriverDirectoryW(NULL, (LPWSTR)kinds[index], 1, (BYTE *)text, sizeof text, &needed);
		CharLowerW(text);
		note("driver folder %d: %d %u", index, done, done ? 0 : GetLastError());
		note(" [%S] %d", text, done ? (int)(needed - (lstrlenW(text) + 1) * 2) : 0);
		*text = 0;
		SetLastError(0);
		done = GetPrintProcessorDirectoryW(NULL, (LPWSTR)kinds[index], 1, (BYTE *)text, sizeof text, &needed);
		CharLowerW(text);
		note(" processor %d %u", done, done ? 0 : GetLastError());
		note(" [%S]\n", text);
	}
	SetLastError(0);
	BOOL done = GetPrinterDriverDirectoryW(NULL, NULL, 1, (BYTE *)text, 4, &needed);
	note("small %d %u", done, GetLastError());
	done = GetPrinterDriverDirectoryA(NULL, NULL, 1, (BYTE *)narrow, sizeof narrow, &needed);
	note(" narrow %d %d\n", done, (int)needed - lstrlenA(narrow));
}

/* ---- values of a printer ---- */

static void values(void)
{
	static const WCHAR key[] = L"RavenTest";
	BYTE bytes[256];
	WCHAR name[64], text[128];
	DWORD kind = 7, needed = 0, count = 7, number = 5;
	note("set %u", SetPrinterDataW(printer, (LPWSTR)L"Raven number", REG_DWORD, (BYTE *)&number, 4));
	note(" text %u", SetPrinterDataExW(printer, key, L"Words", REG_SZ, (BYTE *)L"some", 10));
	note(" bytes %u\n", SetPrinterDataExW(printer, key, L"Bytes", REG_BINARY, (BYTE *)"abc", 3));
	number = 0;
	note("get %u", GetPrinterDataW(printer, (LPWSTR)L"Raven number", &kind, (BYTE *)&number, 4, &needed));
	note(" %u %u %u", kind, number, needed);
	note(" driver data %u", GetPrinterDataExW(printer, L"PrinterDriverData", L"Raven number", &kind, (BYTE *)&number, 4, &needed));
	note(" small %u", GetPrinterDataExW(printer, key, L"Words", &kind, bytes, 2, &needed));
	note(" %u %u", kind, needed);
	note(" missing %u", GetPrinterDataExW(printer, key, L"Nothing", &kind, bytes, 2, &needed));
	note(" no key %u\n", GetPrinterDataExW(printer, L"Raven none", L"Nothing", &kind, bytes, 2, &needed));
	note("narrow %u", GetPrinterDataExA(printer, "RavenTest", "Words", &kind, bytes, sizeof bytes, &needed));
	note(" [%s] %u\n", (char *)bytes, needed);
	note("all %u", EnumPrinterDataExW(printer, key, NULL, 0, &needed, &count));
	note(" %d %u", needed != 0, count);
	PRINTER_ENUM_VALUESW *all = LocalAlloc(LPTR, needed);
	note(" then %u", EnumPrinterDataExW(printer, key, (BYTE *)all, needed, &needed, &count));
	note(" %u\n", count);
	for (DWORD index = 0; index < count && index < 4; ++index)
		note("  [%S] %u type %u data %u\n", all[index].pValueName, all[index].cbValueName, all[index].dwType, all[index].cbData);
	number = 0;
	kind = 7;
	count = EnumPrinterDataW(printer, 0, NULL, 0, &needed, NULL, NULL, 0, &number);
	note("one %u sizes %d %d", count, needed != 0, number != 0);
	note(" past %u\n", EnumPrinterDataW(printer, 4000, name, sizeof name, &needed, &kind, bytes, sizeof bytes, &number));
	note("keys %u", EnumPrinterKeyW(printer, L"", NULL, 0, &needed));
	note(" %d", needed != 0);
	WCHAR *keys = LocalAlloc(LPTR, needed + 2);
	note(" then %u", EnumPrinterKeyW(printer, L"", keys, needed, &needed));
	BOOL found = FALSE;
	for (const WCHAR *at = keys; *at; at += lstrlenW(at) + 1)
		found |= !lstrcmpW(at, key);
	note(" found %d", found);
	note(" below %u", EnumPrinterKeyW(printer, key, text, sizeof text, &needed));
	note(" %u", needed);
	note(" none %u\n", EnumPrinterKeyW(printer, L"Raven none", text, sizeof text, &needed));
	note("drop %u", DeletePrinterDataExW(printer, key, L"Bytes"));
	note(" again %u", DeletePrinterDataExW(printer, key, L"Bytes"));
	note(" key %u", DeletePrinterKeyW(printer, key));
	note(" again %u", DeletePrinterKeyW(printer, key));
	note(" number %u", DeletePrinterDataW(printer, (LPWSTR)L"Raven number"));
	note(" gone %u\n", GetPrinterDataW(printer, (LPWSTR)L"Raven number", &kind, (BYTE *)&number, 4, &needed));
	/* What the spooler itself says, of no printer. */
	HANDLE server = NULL;
	note("server %d", OpenPrinterW(NULL, &server, NULL));
	note(" %u", GetPrinterDataW(server, (LPWSTR)L"MajorVersion", &kind, (BYTE *)&number, 4, &needed));
	note(" %u %u", kind, number);
	note(" %u", GetPrinterDataW(server, (LPWSTR)L"DefaultSpoolDirectory", &kind, (BYTE *)text, sizeof text, &needed));
	CharLowerW(text);
	note(" %u [%S]", kind, text);
	note(" %u", GetPrinterDataW(server, (LPWSTR)L"Architecture", &kind, (BYTE *)text, sizeof text, &needed));
	note(" %u [%S]", kind, text);
	note(" %u\n", GetPrinterDataW(server, (LPWSTR)L"Nothing", &kind, (BYTE *)text, sizeof text, &needed));
	ClosePrinter(server);
	note("wrong %u\n", GetPrinterDataW(NULL, (LPWSTR)L"MajorVersion", &kind, (BYTE *)&number, 4, &needed));
}

/* ---- forms ---- */

static void forms(void)
{
	FORM_INFO_1W form = {FORM_USER, (LPWSTR)L"Raven label", {100000, 50000}, {1000, 2000, 99000, 48000}};
	BYTE bytes[512];
	DWORD needed = 0, count = 0, before = 0;
	const FORM_INFO_1W *got = (FORM_INFO_1W *)bytes;
	EnumFormsW(printer, 1, NULL, 0, &needed, &before);
	SetLastError(0);
	note("form %d", AddFormW(printer, 1, (BYTE *)&form));
	SetLastError(0);
	note(" again %d", AddFormW(printer, 1, (BYTE *)&form));
	note(" %u", GetLastError());
	note(" get %d", GetFormW(printer, (LPWSTR)L"Raven label", 1, bytes, sizeof bytes, &needed));
	note(" flags %u [%S] %d", got->Flags, got->pName, (int)got->Size.cx);
	note(" %d %d %d\n", (int)got->Size.cy, (int)got->ImageableArea.left, (int)got->ImageableArea.bottom);
	form.Size.cx = 90000;
	form.ImageableArea.right = 90000;
	SetLastError(0);
	note("change %d", SetFormW(printer, (LPWSTR)L"Raven label", 1, (BYTE *)&form));
	note(" %d", GetFormW(printer, (LPWSTR)L"Raven label", 1, bytes, sizeof bytes, &needed));
	note(" %d", (int)got->Size.cx);
	note(" delete %d", DeleteFormW(printer, (LPWSTR)L"Raven label"));
	SetLastError(0);
	note(" again %d", DeleteFormW(printer, (LPWSTR)L"Raven label"));
	note(" %u", GetLastError());
	SetLastError(0);
	note(" built in %d", DeleteFormW(printer, (LPWSTR)L"A4"));
	note(" %u", GetLastError());
	form.pName = NULL;
	SetLastError(0);
	note(" no name %d", AddFormW(printer, 1, (BYTE *)&form));
	note(" %u\n", GetLastError());
}

/* ---- the rest ---- */

static void others(void)
{
	BYTE bytes[8192];
	char narrow_name[128];
	DWORD needed = 0;
	PRINTER_DEFAULTSW defaults = {0};
	const HMODULE library = GetModuleHandleW(L"winspool.drv");
	HANDLE (WINAPI *const spool_file)(HANDLE) = (void *)GetProcAddress(library, "GetSpoolFileHandle");
	LONG (WINAPI *const extended)(HWND, HANDLE, LPDEVMODEA, LPSTR, LPSTR, LPDEVMODEA, LPSTR, DWORD) = (void *)GetProcAddress(library, "ExtDeviceMode");
	DEVMODEW *mode = (DEVMODEW *)bytes;
	const LONG size = DocumentPropertiesW(NULL, printer, printer_name, NULL, NULL, 0);
	ZeroMemory(bytes, sizeof bytes);
	DocumentPropertiesW(NULL, printer, printer_name, mode, NULL, DM_OUT_BUFFER);
	note("mode %d", IsValidDevmodeW(mode, (SIZE_T)size));
	note(" none %d", IsValidDevmodeW(NULL, (SIZE_T)size));
	note(" short %d", IsValidDevmodeW(mode, 100));
	mode->dmSize = 10;
	note(" wrong %d", IsValidDevmodeW(mode, (SIZE_T)size));
	mode->dmSize = sizeof *mode;
	mode->dmDriverExtra = 8000;
	note(" extra %d\n", IsValidDevmodeW(mode, (SIZE_T)size));
	note("reset %d", ResetPrinterW(printer, &defaults));
	SetLastError(0);
	note(" wrong %d", ResetPrinterW(NULL, &defaults));
	note(" %u", GetLastError());
	SetLastError(0);
	note(" read %d", ReadPrinter(printer, bytes, 4, &needed));
	note(" %u", GetLastError());
	SetLastError(0);
	note(" spool file %d", spool_file(printer) == INVALID_HANDLE_VALUE);
	note(" %u\n", GetLastError());
	WideCharToMultiByte(CP_ACP, 0, printer_name, -1, narrow_name, 128, NULL, NULL);
	note("extended %d", (int)extended(NULL, NULL, NULL, narrow_name, NULL, NULL, NULL, 0) > 0);
	note(" settings %d", (int)AdvancedDocumentPropertiesW(NULL, printer, printer_name, NULL, NULL));
	note(" free %d\n", FreePrinterNotifyInfo(NULL));
	PORT_INFO_1W port = {(LPWSTR)L"FILE:"};
	SetLastError(0);
	BOOL (WINAPI *const add_port)(LPWSTR, DWORD, LPBYTE, LPWSTR) = (void *)GetProcAddress(library, "AddPortExW");
	note("port %d", add_port(NULL, 1, (BYTE *)&port, (LPWSTR)L"Local Port"));
	note(" %u", GetLastError());
	SetLastError(0);
	note(" monitor %d", AddMonitorW(NULL, 1, bytes));
	note(" %u", GetLastError());
	SetLastError(0);
	note(" drop %d", DeleteMonitorW(NULL, NULL, (LPWSTR)L"Raven none"));
	note(" %u", GetLastError());
	SetLastError(0);
	note(" processor %d", DeletePrintProcessorW(NULL, NULL, (LPWSTR)L"Raven none"));
	note(" %u", GetLastError());
	SetLastError(0);
	note(" driver %d", DeletePrinterDriverW(NULL, NULL, (LPWSTR)L"Raven none"));
	note(" %u", GetLastError());
	SetLastError(0);
	note(" connection %d", DeletePrinterConnectionW((LPWSTR)L"\\\\raven\\none"));
	note(" %u\n", GetLastError());
}

int raven_entry(void)
{
	DWORD size = ARRAYSIZE(printer_name);
	PRINTER_DEFAULTSW defaults = {NULL, NULL, PRINTER_ALL_ACCESS};
#ifndef SHOW_LINES
	measured_sums = answers;
	measured_count = ARRAYSIZE(answers);
#endif
	if (!GetDefaultPrinterW(printer_name, &size))
		lstrcpyW(printer_name, L"Microsoft Print to PDF");
	note("open %d\n", OpenPrinterW(printer_name, &printer, &defaults));
	lists();
	folders();
	values();
	forms();
	others();
	ClosePrinter(printer);
	measured_end();
	return 0;
}
