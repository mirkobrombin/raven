/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
#include "input_private.h"

/* The rest of imm32.dll: what it says of the input method of the host, and what belongs to the input methods of Windows, none of which is
 * installed. */

static const WCHAR description[] = L"Linux Input Method";

BOOL WINAPI ImmIsIME(HKL layout) { return host_has_input; }

DWORD WINAPI ImmGetProperty(HKL layout, DWORD index)
{
	if (!host_has_input)
		return 0;
	switch (index) {
	case IGP_GETIMEVERSION: return IMEVER_0400;
	case IGP_PROPERTY: return IME_PROP_UNICODE | IME_PROP_AT_CARET;
	case IGP_CONVERSION: return IME_CMODE_NATIVE | IME_CMODE_FULLSHAPE;
	case IGP_SETCOMPSTR: return SCS_CAP_COMPSTR;
	}
	return 0;
}

UINT WINAPI ImmGetDescriptionW(HKL layout, LPWSTR out, UINT room)
{
	if (!host_has_input)
		return 0;
	if (!room)
		return lstrlenW(description);
	lstrcpynW(out, description, room);
	return lstrlenW(out);
}

UINT WINAPI ImmGetDescriptionA(HKL layout, LPSTR out, UINT room)
{
	if (!host_has_input)
		return 0;
	if (!room)
		return lstrlenW(description);
	return WideCharToMultiByte(CP_ACP, 0, description, -1, out, room, NULL, NULL) ? lstrlenA(out) : 0;
}

/* The key an input method took, which the host keeps to itself. */
UINT WINAPI ImmGetVirtualKey(HWND window) { return VK_PROCESSKEY; }

LRESULT WINAPI ImmRequestMessageW(HIMC given, WPARAM wparam, LPARAM lparam)
{
	const context *const self = context_of(given);
	return self && IsWindow(self->open.window) ? SendMessageW(self->open.window, WM_IME_REQUEST, wparam, lparam) : 0;
}

LRESULT WINAPI ImmRequestMessageA(HIMC given, WPARAM wparam, LPARAM lparam) { return ImmRequestMessageW(given, wparam, lparam); }

/* Sends the messages that the holder of a context left in it. */
BOOL WINAPI ImmGenerateMessage(HIMC given)
{
	context *const self = context_of(given);
	const made_message *made;
	DWORD index;
	if (!self)
		return FALSE;
	if ((made = ImmLockIMCC(self->open.messages))) {
		const DWORD count = min(self->open.message_count, ImmGetIMCCSize(self->open.messages) / sizeof *made);
		for (index = 0; index < count; ++index)
			SendMessageW(self->open.window, made[index].message, made[index].wparam, made[index].lparam);
		ImmUnlockIMCC(self->open.messages);
	}
	self->open.message_count = 0;
	return TRUE;
}

/* candidates, which the host shows and keeps */

DWORD WINAPI ImmGetCandidateListCountW(HIMC given, LPDWORD count)
{
	if (count)
		*count = 0;
	return 0;
}

DWORD WINAPI ImmGetCandidateListCountA(HIMC given, LPDWORD count) { return ImmGetCandidateListCountW(given, count); }

DWORD WINAPI ImmGetCandidateListW(HIMC given, DWORD index, LPCANDIDATELIST out, DWORD room) { return 0; }

DWORD WINAPI ImmGetCandidateListA(HIMC given, DWORD index, LPCANDIDATELIST out, DWORD room) { return 0; }

DWORD WINAPI ImmGetGuideLineW(HIMC given, DWORD index, LPWSTR out, DWORD room) { return 0; }

DWORD WINAPI ImmGetGuideLineA(HIMC given, DWORD index, LPSTR out, DWORD room) { return 0; }

DWORD WINAPI ImmGetConversionListW(HKL layout, HIMC given, LPCWSTR text, LPCANDIDATELIST out, DWORD room, UINT flags) { return 0; }

DWORD WINAPI ImmGetConversionListA(HKL layout, HIMC given, LPCSTR text, LPCANDIDATELIST out, DWORD room, UINT flags) { return 0; }

/* input methods of Windows */

HKL WINAPI ImmInstallIMEW(LPCWSTR file, LPCWSTR name)
{
	SetLastError(ERROR_CALL_NOT_IMPLEMENTED);
	return NULL;
}

HKL WINAPI ImmInstallIMEA(LPCSTR file, LPCSTR name) { return ImmInstallIMEW(NULL, NULL); }

UINT WINAPI ImmGetIMEFileNameW(HKL layout, LPWSTR out, UINT room)
{
	if (out && room)
		*out = 0;
	return 0;
}

UINT WINAPI ImmGetIMEFileNameA(HKL layout, LPSTR out, UINT room)
{
	if (out && room)
		*out = 0;
	return 0;
}

BOOL WINAPI ImmConfigureIMEW(HKL layout, HWND window, DWORD mode, LPVOID data) { return FALSE; }

BOOL WINAPI ImmConfigureIMEA(HKL layout, HWND window, DWORD mode, LPVOID data) { return FALSE; }

LRESULT WINAPI ImmEscapeW(HKL layout, HIMC given, UINT escape, LPVOID data) { return 0; }

LRESULT WINAPI ImmEscapeA(HKL layout, HIMC given, UINT escape, LPVOID data) { return 0; }

BOOL WINAPI ImmRegisterWordW(HKL layout, LPCWSTR reading, DWORD style, LPCWSTR word) { return FALSE; }

BOOL WINAPI ImmRegisterWordA(HKL layout, LPCSTR reading, DWORD style, LPCSTR word) { return FALSE; }

BOOL WINAPI ImmUnregisterWordW(HKL layout, LPCWSTR reading, DWORD style, LPCWSTR word) { return FALSE; }

BOOL WINAPI ImmUnregisterWordA(HKL layout, LPCSTR reading, DWORD style, LPCSTR word) { return FALSE; }

UINT WINAPI ImmGetRegisterWordStyleW(HKL layout, UINT count, LPSTYLEBUFW out) { return 0; }

UINT WINAPI ImmGetRegisterWordStyleA(HKL layout, UINT count, LPSTYLEBUFA out) { return 0; }

UINT WINAPI ImmEnumRegisterWordW(HKL layout, REGISTERWORDENUMPROCW visit, LPCWSTR reading, DWORD style, LPCWSTR word, LPVOID data) { return 0; }

UINT WINAPI ImmEnumRegisterWordA(HKL layout, REGISTERWORDENUMPROCA visit, LPCSTR reading, DWORD style, LPCSTR word, LPVOID data) { return 0; }

DWORD WINAPI ImmGetImeMenuItemsW(HIMC given, DWORD flags, DWORD type, LPIMEMENUITEMINFOW parent, LPIMEMENUITEMINFOW out, DWORD size) { return 0; }

DWORD WINAPI ImmGetImeMenuItemsA(HIMC given, DWORD flags, DWORD type, LPIMEMENUITEMINFOA parent, LPIMEMENUITEMINFOA out, DWORD size) { return 0; }

/* hot keys and the on-screen keyboard of an input method */

BOOL WINAPI ImmSimulateHotKey(HWND window, DWORD key) { return FALSE; }

BOOL WINAPI ImmGetHotKey(DWORD key, UINT *modifiers, UINT *code, HKL *layout) { return FALSE; }

BOOL WINAPI ImmSetHotKey(DWORD key, UINT modifiers, UINT code, HKL layout) { return FALSE; }

HWND WINAPI ImmCreateSoftKeyboard(UINT type, HWND owner, int x, int y) { return NULL; }

BOOL WINAPI ImmDestroySoftKeyboard(HWND window) { return FALSE; }

BOOL WINAPI ImmShowSoftKeyboard(HWND window, int command) { return FALSE; }
