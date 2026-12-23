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

EXPORT HRESULT WINAPI GetNumberOfPhysicalMonitorsFromIDirect3DDevice9(IDirect3DDevice9 *device, LPDWORD count)
{
	HMONITOR display;
	const HRESULT status = display_of(device, &display);

	if (FAILED(status))
		return status;
	return GetNumberOfPhysicalMonitorsFromHMONITOR(display, count) ? S_OK : HRESULT_FROM_WIN32(GetLastError());
}

EXPORT HRESULT WINAPI GetPhysicalMonitorsFromIDirect3DDevice9(IDirect3DDevice9 *device, DWORD count, LPPHYSICAL_MONITOR monitors)
{
	HMONITOR display;
	const HRESULT status = display_of(device, &display);

	if (FAILED(status))
		return status;
	return GetPhysicalMonitorsFromHMONITOR(display, count, monitors) ? S_OK : HRESULT_FROM_WIN32(GetLastError());
}

EXPORT BOOL WINAPI DestroyPhysicalMonitor(HANDLE monitor)
{
	LONG *const at = slot(monitor);

	return at && InterlockedExchange(at, 0) ? TRUE : fail(NOT_A_MONITOR_HANDLE);
}

EXPORT BOOL WINAPI DestroyPhysicalMonitors(DWORD count, LPPHYSICAL_MONITOR monitors)
{
	DWORD index;

	if (!count || !monitors)
		return fail(ERROR_INVALID_PARAMETER);
	/* The array may have had room for more than there were. */
	for (index = 0; index < count; ++index)
		if (monitors[index].hPhysicalMonitor && !DestroyPhysicalMonitor(monitors[index].hPhysicalMonitor))
			return FALSE;
	return TRUE;
}

/* ---- what they are set to ---- */

EXPORT BOOL WINAPI GetMonitorCapabilities(HANDLE monitor, LPDWORD capabilities, LPDWORD temperatures)
{
	if (capabilities)
		*capabilities = MC_CAPS_NONE;
	if (temperatures)
		*temperatures = 0;
	return silent(monitor);
}

EXPORT BOOL WINAPI SaveCurrentMonitorSettings(HANDLE monitor) { return silent(monitor); }
EXPORT BOOL WINAPI SaveCurrentSettings(HANDLE monitor) { return silent(monitor); }
EXPORT BOOL WINAPI DegaussMonitor(HANDLE monitor) { return silent(monitor); }
EXPORT BOOL WINAPI RestoreMonitorFactoryDefaults(HANDLE monitor) { return silent(monitor); }
EXPORT BOOL WINAPI RestoreMonitorFactoryColorDefaults(HANDLE monitor) { return silent(monitor); }
EXPORT BOOL WINAPI GetMonitorTechnologyType(HANDLE monitor, LPMC_DISPLAY_TECHNOLOGY_TYPE kind) { return silent(monitor); }
EXPORT BOOL WINAPI GetMonitorBrightness(HANDLE monitor, LPDWORD least, LPDWORD now, LPDWORD most) { return silent(monitor); }
EXPORT BOOL WINAPI SetMonitorBrightness(HANDLE monitor, DWORD value) { return silent(monitor); }
EXPORT BOOL WINAPI GetMonitorContrast(HANDLE monitor, LPDWORD least, LPDWORD now, LPDWORD most) { return silent(monitor); }
EXPORT BOOL WINAPI SetMonitorContrast(HANDLE monitor, DWORD value) { return silent(monitor); }
EXPORT BOOL WINAPI GetMonitorColorTemperature(HANDLE monitor, LPMC_COLOR_TEMPERATURE value) { return silent(monitor); }
EXPORT BOOL WINAPI SetMonitorColorTemperature(HANDLE monitor, MC_COLOR_TEMPERATURE value) { return silent(monitor); }

EXPORT BOOL WINAPI GetMonitorRedGreenOrBlueDrive(HANDLE monitor, MC_DRIVE_TYPE color, LPDWORD least, LPDWORD now, LPDWORD most) { return silent(monitor); }
EXPORT BOOL WINAPI SetMonitorRedGreenOrBlueDrive(HANDLE monitor, MC_DRIVE_TYPE color, DWORD value) { return silent(monitor); }
EXPORT BOOL WINAPI GetMonitorRedGreenOrBlueGain(HANDLE monitor, MC_GAIN_TYPE color, LPDWORD least, LPDWORD now, LPDWORD most) { return silent(monitor); }
EXPORT BOOL WINAPI SetMonitorRedGreenOrBlueGain(HANDLE monitor, MC_GAIN_TYPE color, DWORD value) { return silent(monitor); }
EXPORT BOOL WINAPI GetMonitorDisplayAreaSize(HANDLE monitor, MC_SIZE_TYPE side, LPDWORD least, LPDWORD now, LPDWORD most) { return silent(monitor); }
EXPORT BOOL WINAPI SetMonitorDisplayAreaSize(HANDLE monitor, MC_SIZE_TYPE side, DWORD value) { return silent(monitor); }
EXPORT BOOL WINAPI GetMonitorDisplayAreaPosition(HANDLE monitor, MC_POSITION_TYPE side, LPDWORD least, LPDWORD now, LPDWORD most) { return silent(monitor); }
EXPORT BOOL WINAPI SetMonitorDisplayAreaPosition(HANDLE monitor, MC_POSITION_TYPE side, DWORD value) { return silent(monitor); }

EXPORT BOOL WINAPI GetVCPFeatureAndVCPFeatureReply(HANDLE monitor, BYTE code, LPMC_VCP_CODE_TYPE kind, LPDWORD now, LPDWORD most) { return silent(monitor); }
EXPORT BOOL WINAPI SetVCPFeature(HANDLE monitor, BYTE code, DWORD value) { return silent(monitor); }
EXPORT BOOL WINAPI GetCapabilitiesStringLength(HANDLE monitor, LPDWORD length) { return silent(monitor); }
EXPORT BOOL WINAPI CapabilitiesRequestAndCapabilitiesReply(HANDLE monitor, LPSTR text, DWORD room) { return silent(monitor); }
EXPORT BOOL WINAPI GetTimingReport(HANDLE monitor, LPMC_TIMING_REPORT report) { return silent(monitor); }
