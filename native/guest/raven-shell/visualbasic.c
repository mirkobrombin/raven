/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven shell component: the performance counters of pdh.dll in the form Visual Basic takes them, whose answers are floating-point numbers. */
#include <windows.h>
#include <pdh.h>
#include <pdhmsg.h>

/* Without a value the answer is zero, and nothing collected yet is no failure. */
double WINAPI PdhVbGetDoubleCounterValue(PDH_HCOUNTER counter, LPLONG status)
{
	typedef PDH_STATUS (WINAPI *formatted)(PDH_HCOUNTER, DWORD, LPDWORD, PPDH_FMT_COUNTERVALUE);
	const formatted ask = (formatted)(void *)GetProcAddress(GetModuleHandleW(L"pdh.dll"), "PdhGetFormattedCounterValue");
	PDH_FMT_COUNTERVALUE value;
	PDH_STATUS result = ask ? ask(counter, PDH_FMT_DOUBLE, NULL, &value) : PDH_INVALID_HANDLE;
	const double number = result == ERROR_SUCCESS ? value.doubleValue : 0;
	if (result == PDH_NO_DATA)
		result = ERROR_SUCCESS;
	if (status)
		*status = (LONG)result;
	return number;
}
