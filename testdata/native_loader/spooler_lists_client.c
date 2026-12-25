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
