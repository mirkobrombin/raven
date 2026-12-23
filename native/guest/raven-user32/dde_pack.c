/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
#include "dde_private.h"

/* The second parameter of a posted DDE message. Where it holds a memory handle and an atom, or a status and one, the two are in a block of
 * global memory of their own. */

static BOOL packed(UINT message)
{
	return message == WM_DDE_ADVISE || message == WM_DDE_DATA || message == WM_DDE_POKE || message == WM_DDE_ACK;
}

LPARAM WINAPI PackDDElParam(UINT message, UINT_PTR low, UINT_PTR high)
{
	HGLOBAL memory;
	UINT_PTR *pair;
	if (message == WM_DDE_EXECUTE)
		return (LPARAM)high;
	if (!packed(message))
		return MAKELPARAM(low, high);
	memory = GlobalAlloc(GMEM_MOVEABLE | GMEM_DDESHARE, 2 * sizeof *pair);
	pair = memory ? GlobalLock(memory) : NULL;
	if (!pair)
		return 0;
	pair[0] = low;
	pair[1] = high;
	GlobalUnlock(memory);
	return (LPARAM)memory;
}

BOOL WINAPI UnpackDDElParam(UINT message, LPARAM lparam, PUINT_PTR low, PUINT_PTR high)
{
	UINT_PTR first = 0, second = 0;
	BOOL valid = TRUE;
	if (message == WM_DDE_EXECUTE) {
		second = (UINT_PTR)lparam;
	} else if (!packed(message)) {
		first = LOWORD(lparam);
		second = HIWORD(lparam);
	} else {
		const UINT_PTR *pair = lparam ? GlobalLock((HGLOBAL)lparam) : NULL;
		valid = pair != NULL;
		if (pair) {
			first = pair[0];
			second = pair[1];
			GlobalUnlock((HGLOBAL)lparam);
		}
	}
	if (low)
		*low = first;
	if (high)
		*high = second;
	return valid;
}

BOOL WINAPI FreeDDElParam(UINT message, LPARAM lparam) { return !packed(message) || !GlobalFree((HGLOBAL)lparam); }

LPARAM WINAPI ReuseDDElParam(LPARAM lparam, UINT from, UINT to, UINT_PTR low, UINT_PTR high)
{
	UINT_PTR *pair;
	if (!packed(from))
		return PackDDElParam(to, low, high);
	if (!packed(to)) {
		FreeDDElParam(from, lparam);
		return PackDDElParam(to, low, high);
	}
	pair = lparam ? GlobalLock((HGLOBAL)lparam) : NULL;
	if (!pair)
		return 0;
	pair[0] = low;
	pair[1] = high;
	GlobalUnlock((HGLOBAL)lparam);
	return lparam;
}

/* Every program of the session runs as the same user, so there is no other identity to take on. */
BOOL WINAPI DdeSetQualityOfService(HWND client, const SECURITY_QUALITY_OF_SERVICE *wanted, SECURITY_QUALITY_OF_SERVICE *previous)
{
	if (!IsWindow(client) || !wanted)
		return FALSE;
	if (previous) {
		previous->Length = sizeof *previous;
		previous->ImpersonationLevel = SecurityImpersonation;
		previous->ContextTrackingMode = SECURITY_STATIC_TRACKING;
		previous->EffectiveOnly = TRUE;
	}
	return TRUE;
}

BOOL WINAPI ImpersonateDdeClientWindow(HWND client, HWND server) { return IsWindow(client) && IsWindow(server); }
