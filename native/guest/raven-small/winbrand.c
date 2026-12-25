/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* winbrand.dll: the names Windows goes by. A text may hold them between percent signs. */
#include <windows.h>

#define EXPORT __declspec(dllexport)

typedef struct {
	const WCHAR *token, *text;
} brand;

static const brand brands[] = {{L"%WINDOWS_GENERIC%", L"Windows"}, {L"%WINDOWS_SHORT%", L"Windows"}, {L"%WINDOWS_PRODUCT%", L"Windows"},
	{L"%WINDOWS_LONG%", NULL}, {L"%WINDOWS_COPYRIGHT%", L"\x00A9 Microsoft Corporation. All rights reserved."},
	{L"%MICROSOFT_COMPANY_NAME%", L"Microsoft Corporation"}};

static BOOL begins(const WCHAR *text, const WCHAR *with)
{
	while (*with)
		if (*text++ != *with++)
			return FALSE;
	return TRUE;
}

/* How long the text becomes, and the text itself when there is room. */
static SIZE_T expand(const WCHAR *text, const WCHAR *product, WCHAR *out)
{
	SIZE_T length = 0;
	while (*text) {
		const WCHAR *put = NULL;
		for (int index = 0; !put && index < (int)ARRAYSIZE(brands); ++index)
			if (begins(text, brands[index].token)) {
				put = brands[index].text ? brands[index].text : product;
				text += lstrlenW(brands[index].token);
			}
		if (!put) {
			if (out)
				out[length] = *text;
			++length;
			++text;
			continue;
		}
		for (; *put; ++put, ++length)
			if (out)
				out[length] = *put;
	}
	if (out)
		out[length] = 0;
	return length + 1;
}

/* The caller frees it with GlobalFree. */
EXPORT PWSTR WINAPI BrandingFormatString(PCWSTR text)
{
	WCHAR product[128] = L"Windows";
	DWORD size = sizeof product;
	WCHAR *made;
	if (!text)
		return NULL;
	RegGetValueW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion", L"ProductName", RRF_RT_REG_SZ, NULL, product, &size);
	if ((made = GlobalAlloc(GMEM_FIXED, expand(text, product, NULL) * sizeof *made)))
		expand(text, product, made);
	return made;
}

EXPORT PWSTR WINAPI BrandingFormatStringForEdition(DWORD edition, PCWSTR unused, PCWSTR text) { return BrandingFormatString(text); }

/* The pictures and texts of basebrd.dll belong to Windows. */
EXPORT HBITMAP WINAPI BrandingLoadBitmap(PCWSTR library, UINT id) { return NULL; }
EXPORT HANDLE WINAPI BrandingLoadImage(PCWSTR library, UINT id, UINT kind, int width, int height, UINT flags) { return NULL; }
EXPORT int WINAPI BrandingLoadString(PCWSTR library, UINT id, PWSTR text, int size)
{
	if (text && size > 0)
		*text = 0;
	return 0;
}

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, LPVOID reserved) { return TRUE; }
