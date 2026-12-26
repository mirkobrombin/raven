/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven shell component: the entry of a container's Edit menu that holds the verbs of the selected object (oledlg.dll). An object with one
 * verb gets a plain entry, one with more a popup, which also offers to convert the object when the container does. */
#define CINTERFACE
#define COBJMACROS
#include <windows.h>
#include <ole2.h>

enum { TEXT_SIZE = 256 };

/* A verb's name as a part of a longer one, without the mark of its letter. */
static void plain_name(WCHAR *to, const WCHAR *from)
{
	WCHAR *const end = to + TEXT_SIZE - 1;
	for (; *from && to < end; ++from)
		if (*from != L'&' || from[1] == L'&')
			*to++ = *from;
	*to = 0;
}

/* The verbs that belong in a menu and whose number the container has room for: the count, their menu, and the name of the first. */
static int collect_verbs(IOleObject *object, UINT first, UINT last, HMENU menu, WCHAR *name)
{
	IEnumOLEVERB *verbs;
	OLEVERB verb;
	int count = 0;
	if (FAILED(IOleObject_EnumVerbs(object, &verbs)) || !verbs)
		return 0;
	while (IEnumOLEVERB_Next(verbs, 1, &verb, NULL) == S_OK) {
		if (verb.grfAttribs & OLEVERBATTRIB_ONCONTAINERMENU && verb.lpszVerbName && (!last || first + (UINT)verb.lVerb <= last)) {
			AppendMenuW(menu, verb.fuFlags, first + (UINT)verb.lVerb, verb.lpszVerbName);
			if (!count++)
				plain_name(name, verb.lpszVerbName);
		}
		CoTaskMemFree(verb.lpszVerbName);
	}
	IEnumOLEVERB_Release(verbs);
	return count;
}

BOOL WINAPI OleUIAddVerbMenuW(IOleObject *object, LPCWSTR type, HMENU menu, UINT place, UINT first, UINT last, BOOL convert, UINT convert_id, HMENU *popup)
{
	WCHAR text[3 * TEXT_SIZE], name[TEXT_SIZE], kind[TEXT_SIZE] = L"";
	LPOLESTR own = NULL;
	if (popup)
		*popup = NULL;
	if (!menu)
		return FALSE;
	/* The entry takes the place of the one before it. */
	DeleteMenu(menu, place, MF_BYPOSITION);
	if (!object || !popup) {
		InsertMenuW(menu, place, MF_BYPOSITION | MF_STRING | MF_GRAYED, first, L"&Object");
		return FALSE;
	}
	if (!type && SUCCEEDED(IOleObject_GetUserType(object, USERCLASSTYPE_SHORT, &own)))
		type = own;
	if (type)
		lstrcpynW(kind, type, TEXT_SIZE);
	CoTaskMemFree(own);
	const HMENU verbs = CreatePopupMenu();
	const int count = collect_verbs(object, first, last, verbs, name);
	if (count + !!convert > 1) {
		if (convert) {
			AppendMenuW(verbs, MF_SEPARATOR, 0, NULL);
			AppendMenuW(verbs, MF_STRING, convert_id, L"&Convert...");
		}
		wsprintfW(text, L"%s &Object", kind);
		InsertMenuW(menu, place, MF_BYPOSITION | MF_POPUP | MF_STRING, (UINT_PTR)verbs, text);
		*popup = verbs;
		return TRUE;
	}
	DestroyMenu(verbs);
	if (count)
		wsprintfW(text, L"%s %s &Object", name, kind);
	else
		wsprintfW(text, convert ? L"Convert %s &Object..." : L"%s &Object", kind);
	InsertMenuW(menu, place, MF_BYPOSITION | MF_STRING | (count || convert ? 0 : MF_GRAYED), count ? first : convert ? convert_id : first, text);
	return count || convert;
}

BOOL WINAPI OleUIAddVerbMenuA(IOleObject *object, LPCSTR type, HMENU menu, UINT place, UINT first, UINT last, BOOL convert, UINT convert_id, HMENU *popup)
{
	WCHAR wide[TEXT_SIZE];
	if (type)
		wide[MultiByteToWideChar(CP_ACP, 0, type, -1, wide, TEXT_SIZE - 1)] = 0;
	return OleUIAddVerbMenuW(object, type ? wide : NULL, menu, place, first, last, convert, convert_id, popup);
}
