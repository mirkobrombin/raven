/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 *
 * Performance counters: queries collected twice, values of one instance and of all, paths put together and taken apart, and the lists of
 * objects and instances; with them the memory and processor times the system calls give. The exit code names the first check that failed. */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <pdh.h>
#include <pdhmsg.h>

static union {
	PDH_FMT_COUNTERVALUE_ITEM_W items[1];
	PDH_COUNTER_PATH_ELEMENTS_W path;
	WCHAR text[32768];
} buffer;

static int has(const WCHAR *list, const WCHAR *wanted)
{
	for (; *list; list += lstrlenW(list) + 1)
		if (!lstrcmpW(list, wanted))
			return 1;
	return 0;
}

static int queries(void)
{
	PDH_HQUERY query;
	PDH_HCOUNTER processor, memory, all, own, counter;
	PDH_FMT_COUNTERVALUE value;
	DWORD type, size = 0, count = 0;
	if (PdhOpenQueryW(NULL, 0, &query) || PdhCollectQueryData(query) != (LONG)PDH_NO_DATA)
		return 10;
	if (PdhAddEnglishCounterW(query, L"\\Processor(_Total)\\% Processor Time", 7, &processor) || PdhAddCounterA(query, "\\Memory\\Available MBytes", 0, &memory) ||
		PdhAddCounterW(query, L"\\Processor(*)\\% Idle Time", 0, &all) || PdhAddCounterW(query, L"\\Process(performance*)\\ID Process", 0, &own))
		return 11;
	if (PdhAddCounterW(query, L"\\No object\\Counter", 0, &counter) != (LONG)PDH_CSTATUS_NO_OBJECT || PdhAddCounterW(query, L"\\Memory\\No counter", 0, &counter) != (LONG)PDH_CSTATUS_NO_COUNTER ||
		PdhAddCounterW(query, L"Memory", 0, &counter) != (LONG)PDH_INVALID_PATH)
		return 12;
	/* A share of time takes two collections. */
	if (PdhCollectQueryData(query) || PdhGetFormattedCounterValue(processor, PDH_FMT_DOUBLE, NULL, &value) != (LONG)PDH_INVALID_DATA)
		return 13;
	Sleep(200);
	if (PdhCollectQueryData(query) || PdhGetFormattedCounterValue(processor, PDH_FMT_DOUBLE, &type, &value) || value.CStatus || value.doubleValue < 0 || value.doubleValue > 100)
		return 14;
	if (PdhGetFormattedCounterValue(memory, PDH_FMT_LONG, NULL, &value) || value.longValue <= 0)
		return 15;
	if (PdhGetFormattedCounterValue(own, PDH_FMT_LONG, NULL, &value) || (DWORD)value.longValue != GetCurrentProcessId())
		return 16;
	if (PdhGetFormattedCounterArrayW(all, PDH_FMT_DOUBLE, &size, &count, NULL) != (LONG)PDH_MORE_DATA || count < 2 || size > sizeof buffer)
		return 17;
	if (PdhGetFormattedCounterArrayW(all, PDH_FMT_DOUBLE, &size, &count, buffer.items) || lstrcmpW(buffer.items[0].szName, L"0") || buffer.items[0].FmtValue.CStatus)
		return 18;
	return PdhRemoveCounter(own) || PdhCloseQuery(query) || PdhCloseQuery(query) != (LONG)PDH_INVALID_HANDLE ? 19 : 0;
}

static int paths(void)
{
	PDH_COUNTER_PATH_ELEMENTS_W parts = {NULL, NULL, NULL, NULL, (DWORD)-1, NULL};
	static WCHAR path[256], object[] = L"PhysicalDisk", instance[] = L"_Total", counter[] = L"% Disk Time";
	DWORD size = 256, other;
	parts.szObjectName = object;
	parts.szInstanceName = instance;
	parts.szCounterName = counter;
	if (PdhMakeCounterPathW(&parts, path, &size, 0) || lstrcmpW(path, L"\\PhysicalDisk(_Total)\\% Disk Time") || size != (DWORD)lstrlenW(path) + 1)
		return 20;
	size = sizeof buffer;
	if (PdhParseCounterPathW(L"\\\\host\\Process(parent/child#2)\\Working Set", &buffer.path, &size, 0) || lstrcmpW(buffer.path.szMachineName, L"\\\\host") ||
		lstrcmpW(buffer.path.szInstanceName, L"child") || lstrcmpW(buffer.path.szParentInstance, L"parent") || buffer.path.dwInstanceIndex != 2)
		return 21;
	if (PdhValidatePathW(L"\\System\\Processes") || PdhValidatePathW(L"\\Processor(none)\\% User Time") != (LONG)PDH_CSTATUS_NO_INSTANCE)
		return 22;
	size = 32768;
	if (PdhExpandWildCardPathW(NULL, L"\\Processor(*)\\% User Time", buffer.text, &size, 0) || !has(buffer.text, L"\\Processor(_Total)\\% User Time") || !has(buffer.text, L"\\Processor(0)\\% User Time"))
		return 23;
	size = 32768;
	if (PdhEnumObjectsW(NULL, NULL, buffer.text, &size, PERF_DETAIL_WIZARD, FALSE) || !has(buffer.text, L"Memory") || !has(buffer.text, L"Process"))
		return 24;
	size = other = 16384;
	if (PdhEnumObjectItemsW(NULL, NULL, L"Processor", buffer.text, &size, buffer.text + 16384, &other, PERF_DETAIL_WIZARD, 0) || !has(buffer.text, L"% Processor Time") || !has(buffer.text + 16384, L"_Total"))
		return 25;
	size = 256;
	return PdhLookupPerfNameByIndexW(NULL, 238, path, &size) || lstrcmpW(path, L"Processor") || PdhLookupPerfIndexByNameW(NULL, L"Memory", &size) || size != 4 ? 26 : 0;
}

static int system_calls(void)
{
	MEMORYSTATUSEX memory = {sizeof memory};
	ULARGE_INTEGER idle, kernel, user, later;
	if (!GlobalMemoryStatusEx(&memory) || memory.dwMemoryLoad > 100 || !memory.ullAvailPhys || memory.ullAvailPhys > memory.ullTotalPhys || memory.ullTotalPageFile < memory.ullTotalPhys)
		return 30;
	if (!GetSystemTimes((FILETIME *)&idle, (FILETIME *)&kernel, (FILETIME *)&user) || kernel.QuadPart < idle.QuadPart || !user.QuadPart)
		return 31;
	Sleep(100);
	return GetSystemTimes(NULL, (FILETIME *)&later, NULL) && later.QuadPart > kernel.QuadPart ? 0 : 32;
}

int raven_entry(void)
{
	int failed;
	(void)((failed = queries()) || (failed = paths()) || (failed = system_calls()));
	return failed;
}
