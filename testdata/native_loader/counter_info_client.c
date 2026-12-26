/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 *
 * What performance counters tell about themselves, and their values worked out from raw ones. */
#include <windows.h>
#include <pdh.h>
#include <pdhmsg.h>
#include "measured_lines.h"
#include "counter_info_answers.inc"

static void info(HCOUNTER counter)
{
	static BYTE room[4096];
	PDH_COUNTER_INFO_W *const wide = (PDH_COUNTER_INFO_W *)room;
	DWORD size = 0;
	note("size %x", PdhGetCounterInfoW(counter, FALSE, &size, NULL));
	note(" %d", size > sizeof *wide);
	size = 10;
	note(" small %x", PdhGetCounterInfoW(counter, FALSE, &size, wide));
	note(" none %x", PdhGetCounterInfoW(NULL, FALSE, &size, wide));
	size = sizeof room;
	note(" whole %x", PdhGetCounterInfoW(counter, FALSE, &size, wide));
	note(" %x %d %d", wide->dwType, wide->lScale, wide->lDefaultScale);
	note(" user %d query %d", (int)wide->dwUserData, (int)wide->dwQueryUserData);
	/* The name of the machine is in front when the path has one. */
	const WCHAR *path = wide->szFullPath;
	if (path[0] == '\\' && path[1] == '\\')
		for (path += 2; *path && *path != '\\'; ++path)
			;
	note(" [%S]", path);
	note(" [%S]", wide->szObjectName ? wide->szObjectName : L"none");
	note(" [%S]", wide->szInstanceName ? wide->szInstanceName : L"none");
	note(" [%S]", wide->szParentInstance ? wide->szParentInstance : L"none");
	note(" %d [%S]", (int)wide->dwInstanceIndex, wide->szCounterName ? wide->szCounterName : L"none");
	note(" told %d\n", wide->szExplainText != NULL);
	PDH_COUNTER_INFO_A *const narrow = (PDH_COUNTER_INFO_A *)room;
	size = sizeof room;
	note("narrow %x", PdhGetCounterInfoA(counter, FALSE, &size, narrow));
	note(" [%s]\n", narrow->szCounterName ? narrow->szCounterName : "none");
}

static void values(HCOUNTER level, HCOUNTER share)
{
	PDH_RAW_COUNTER first = {PDH_CSTATUS_VALID_DATA, {1000, 0}, 4000, 1000000, 1}, second = {PDH_CSTATUS_VALID_DATA, {2000, 0}, 9000, 1010000, 1};
	PDH_FMT_COUNTERVALUE value = {0};
	LONGLONG base = 0;
	note("level %x", PdhCalculateCounterFromRawValue(level, PDH_FMT_LONG, &second, NULL, &value));
	note(" %d", value.longValue);
	note(" with %x", PdhCalculateCounterFromRawValue(level, PDH_FMT_LONG, &second, &first, &value));
	note(" %d\n", value.longValue);
	note("share %x", PdhCalculateCounterFromRawValue(share, PDH_FMT_LONG, &second, &first, &value));
	note(" %d", value.longValue);
	note(" one %x", PdhCalculateCounterFromRawValue(share, PDH_FMT_LONG, &second, NULL, &value));
	note(" none %x", PdhCalculateCounterFromRawValue(share, PDH_FMT_LONG, NULL, &first, &value));
	note(" no counter %x\n", PdhCalculateCounterFromRawValue(NULL, PDH_FMT_LONG, &second, &first, &value));
	note("base %x", PdhGetCounterTimeBase(level, &base));
	note(" %d", base > 0);
	note(" %x", PdhGetCounterTimeBase(level, NULL));
	note(" %x\n", PdhGetCounterTimeBase(NULL, &base));
}

int raven_entry(void)
{
	PDH_HQUERY query = NULL;
	PDH_HCOUNTER level = NULL, share = NULL;
	DWORD type = 77;
#ifndef SHOW_LINES
	measured_sums = answers;
	measured_count = ARRAYSIZE(answers);
#endif
	note("query %x", PdhOpenQueryW(NULL, 21, &query));
	note(" %x", PdhAddEnglishCounterW(query, L"\\System\\Threads", 34, &level));
	note(" %x\n", PdhAddEnglishCounterW(query, L"\\Processor(_Total)\\% Processor Time", 55, &share));
	info(level);
	info(share);
	values(level, share);
	/* The headers leave this one out. */
	PDH_STATUS (WINAPI *const kind)(LPCWSTR, LPDWORD) = (void *)GetProcAddress(GetModuleHandleW(L"pdh.dll"), "PdhGetLogFileTypeW");
	note("log %x", kind(L"C:\\no such log.blg", &type));
	note(" %u", type);
	note(" source %x", PdhSetDefaultRealTimeDataSource(DATA_SOURCE_REGISTRY));
	note(" %x\n", PdhSetDefaultRealTimeDataSource(77));
	PdhCloseQuery(query);
	measured_end();
	return 0;
}
