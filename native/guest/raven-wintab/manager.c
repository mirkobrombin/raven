/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* The calls of a tablet manager, which reconfigures the driver for every program: WTInfo says that there can be none, WTMgrOpen refuses to
 * make one, and the calls that need one fail. */
#include "wintab.h"

HANDLE WINAPI WTMgrOpen(HWND window, UINT message_base)
{
	return NULL;
}

BOOL WINAPI WTMgrClose(HANDLE manager)
{
	return FALSE;
}

BOOL WINAPI WTMgrContextEnum(HANDLE manager, void *callback, LPARAM parameter)
{
	return FALSE;
}

HWND WINAPI WTMgrContextOwner(HANDLE manager, HANDLE context)
{
	return NULL;
}

HANDLE WINAPI WTMgrDefContext(HANDLE manager, BOOL system)
{
	return NULL;
}

HANDLE WINAPI WTMgrDefContextEx(HANDLE manager, UINT device, BOOL system)
{
	return NULL;
}

UINT WINAPI WTMgrDeviceConfig(HANDLE manager, UINT device, HWND window)
{
	return 0;
}

BOOL WINAPI WTMgrExt(HANDLE manager, UINT extension, void *value)
{
	return FALSE;
}

BOOL WINAPI WTMgrCsrEnable(HANDLE manager, UINT cursor, BOOL enable)
{
	return FALSE;
}

BOOL WINAPI WTMgrCsrButtonMap(HANDLE manager, UINT cursor, BYTE *buttons, BYTE *system_buttons)
{
	return FALSE;
}

BOOL WINAPI WTMgrCsrPressureBtnMarks(HANDLE manager, UINT cursor, DWORD normal, DWORD tangent)
{
	return FALSE;
}

BOOL WINAPI WTMgrCsrPressureBtnMarksEx(HANDLE manager, UINT cursor, UINT *normal, UINT *tangent)
{
	return FALSE;
}

BOOL WINAPI WTMgrCsrPressureResponse(HANDLE manager, UINT cursor, UINT *normal, UINT *tangent)
{
	return FALSE;
}

BOOL WINAPI WTMgrCsrExt(HANDLE manager, UINT cursor, UINT extension, void *value)
{
	return FALSE;
}
