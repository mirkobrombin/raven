/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven shell component: icons by file in the forms older programs call, and the icon of the program that opens a document. */
#include "items.h"

UINT WINAPI PrivateExtractIconsW(LPCWSTR, int, int, int, HICON *, UINT *, UINT, UINT);

HICON WINAPI ExtractIconA(HINSTANCE instance, LPCSTR file, UINT index)
{
	WCHAR wide[MAX_PATH];
	return file && MultiByteToWideChar(CP_ACP, 0, file, -1, wide, MAX_PATH) ? ExtractIconW(instance, wide, index) : NULL;
}

HRESULT WINAPI SHDefExtractIconA(LPCSTR file, int index, UINT flags, HICON *large, HICON *small, UINT sizes)
{
	WCHAR wide[MAX_PATH];
	return file && MultiByteToWideChar(CP_ACP, 0, file, -1, wide, MAX_PATH) ? SHDefExtractIconW(wide, index, flags, large, small, sizes) : E_INVALIDARG;
}

UINT WINAPI SHExtractIconsW(LPCWSTR file, int index, int width, int height, HICON *icons, UINT *ids, UINT count, UINT flags)
{
	return PrivateExtractIconsW(file, index, width, height, icons, ids, count, flags);
}

HICON WINAPI DuplicateIcon(HINSTANCE instance, HICON icon) { return CopyIcon(icon); }

BOOL WINAPI FreeIconList(HICON *icons, int count) { return TRUE; }

/* The file and the number are changed to where the icon comes from. */
HICON WINAPI ExtractAssociatedIconW(HINSTANCE instance, LPWSTR file, WORD *index)
{
	WCHAR program[MAX_PATH];
	HICON icon = ExtractIconW(instance, file, *index);
	if ((UINT_PTR)icon > 1)
		return icon;
	*program = 0;
	if ((UINT_PTR)FindExecutableW(file, NULL, program) > 32 && *program) {
		if ((UINT_PTR)(icon = ExtractIconW(instance, program, 0)) > 1) {
			lstrcpynW(file, program, 128);
			*index = 0;
			return icon;
		}
		/* A program without pictures has the one of every program. */
		return LoadIconW(NULL, (LPCWSTR)IDI_APPLICATION);
	}
	/* What nothing opens has the picture of a blank page. */
	*index = 2;
	icon = LoadIconW(LoadLibraryW(L"shell32.dll"), MAKEINTRESOURCEW(1));
	return icon ? icon : LoadIconW(NULL, (LPCWSTR)IDI_APPLICATION);
}

HICON WINAPI ExtractAssociatedIconA(HINSTANCE instance, LPSTR file, WORD *index)
{
	WCHAR wide[MAX_PATH];
	if (!MultiByteToWideChar(CP_ACP, 0, file, -1, wide, MAX_PATH))
		return NULL;
	const HICON icon = ExtractAssociatedIconW(instance, wide, index);
	WideCharToMultiByte(CP_ACP, 0, wide, -1, file, 128, NULL, NULL);
	return icon;
}

HICON WINAPI ExtractAssociatedIconExW(HINSTANCE instance, LPWSTR file, WORD *index, WORD *id)
{
	*id = 0;
	return ExtractAssociatedIconW(instance, file, index);
}

HICON WINAPI ExtractAssociatedIconExA(HINSTANCE instance, LPSTR file, WORD *index, WORD *id)
{
	*id = 0;
	return ExtractAssociatedIconA(instance, file, index);
}
