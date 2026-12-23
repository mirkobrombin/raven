/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* The physical monitors of dxva2.dll. Programs find one behind each display; the runtime has no line to the monitor itself, so what asks it for
 * its settings or changes them fails as with a monitor that cannot be talked to. */
#define COBJMACROS
#include <windows.h>
#include <d3d9.h>
#include <physicalmonitorenumerationapi.h>
#include <highlevelmonitorconfigurationapi.h>
#include <lowlevelmonitorconfigurationapi.h>

#define EXPORT __declspec(dllexport)

/* Missing from winerror.h. */
#define NO_LINE_TO_MONITOR 0xc0262580
#define NOT_A_MONITOR_HANDLE 0xc026258c

/* The handles given out, by their number less one. */
static LONG handles[64];

static BOOL fail(DWORD error)
{
	SetLastError(error);
	return FALSE;
}

static LONG *slot(HANDLE monitor)
{
	const ULONG_PTR number = (ULONG_PTR)monitor;

	return number && number <= ARRAYSIZE(handles) && handles[number - 1] ? &handles[number - 1] : NULL;
}

static BOOL silent(HANDLE monitor) { return fail(slot(monitor) ? NO_LINE_TO_MONITOR : NOT_A_MONITOR_HANDLE); }

static BOOL is_display(HMONITOR display)
{
	MONITORINFO info = {0};

	info.cbSize = sizeof info;
	return GetMonitorInfoW(display, &info);
}

/* ---- which there are ---- */

EXPORT BOOL WINAPI GetNumberOfPhysicalMonitorsFromHMONITOR(HMONITOR display, LPDWORD count)
{
	if (!count)
		return fail(ERROR_INVALID_PARAMETER);
	*count = 0;
	if (!is_display(display))
		return fail(ERROR_INVALID_MONITOR_HANDLE);
	*count = 1;
	return TRUE;
}

EXPORT BOOL WINAPI GetPhysicalMonitorsFromHMONITOR(HMONITOR display, DWORD count, LPPHYSICAL_MONITOR monitors)
{
	static const WCHAR name[] = L"Generic PnP Monitor";
	DWORD index;

	if (!count || !monitors)
		return fail(ERROR_INVALID_PARAMETER);
	if (!is_display(display))
		return fail(ERROR_INVALID_MONITOR_HANDLE);
	for (index = 0; index < ARRAYSIZE(handles); ++index)
		if (!InterlockedCompareExchange(&handles[index], 1, 0)) {
			ZeroMemory(monitors, count * sizeof *monitors);
			monitors->hPhysicalMonitor = (HANDLE)(ULONG_PTR)(index + 1);
			CopyMemory(monitors->szPhysicalMonitorDescription, name, sizeof name);
			return TRUE;
		}
	return fail(ERROR_NOT_ENOUGH_MEMORY);
}

/* The display a Direct3D 9 device draws to. */
static HRESULT display_of(IDirect3DDevice9 *device, HMONITOR *display)
{
	D3DDEVICE_CREATION_PARAMETERS made;
	IDirect3D9 *direct3d;
	HRESULT status;

	if (!device)
		return E_INVALIDARG;
	status = IDirect3DDevice9_GetCreationParameters(device, &made);
	if (SUCCEEDED(status))
		status = IDirect3DDevice9_GetDirect3D(device, &direct3d);
	if (FAILED(status))
		return status;
	*display = IDirect3D9_GetAdapterMonitor(direct3d, made.AdapterOrdinal);
	IDirect3D9_Release(direct3d);
	return S_OK;
}
