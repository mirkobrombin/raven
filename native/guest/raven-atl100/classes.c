/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* The classes of the windows a program makes with ATL, and what they are made from. */
#include "atl.h"

/* Finds or registers the class a program describes, and gives the procedure of the one it was made over. */
#define REGISTER(suffix, letter, INFO, WNDCLASSEX_T) \
ATOM atl_register_##suffix(INFO *info, HINSTANCE module, WNDPROC *over) \
{ \
	WNDCLASSEX_T there = {sizeof(there)}; \
	if (!info->atom) \
	{ \
		if (info->base) \
		{ \
			const letter *name = info->about.lpszClassName; \
			const WNDPROC own = info->about.lpfnWndProc; \
			if (!GetClassInfoEx##suffix(NULL, info->base, &there) && !GetClassInfoEx##suffix(module, info->base, &there)) \
				return 0; \
			info->about = there; \
			info->under = there.lpfnWndProc; \
			info->about.lpszClassName = name; \
			info->about.lpfnWndProc = own; \
		} \
		else \
			info->about.hCursor = LoadCursor##suffix(info->system_cursor ? NULL : module, info->cursor); \
		info->about.cbSize = sizeof(info->about); \
		info->about.hInstance = module; \
		info->about.style &= ~CS_GLOBALCLASS; \
		if (!info->about.lpszClassName) \
		{ \
			wsprintf##suffix(info->made_name, NAME_##suffix, &info->about); \
			info->about.lpszClassName = info->made_name; \
		} \
		there.cbSize = sizeof(there); \
		info->atom = (ATOM)GetClassInfoEx##suffix(module, info->about.lpszClassName, &there); \
		if (!info->atom) \
			info->atom = RegisterClassEx##suffix(&info->about); \
	} \
	if (info->base) \
		*over = info->under; \
	return info->atom; \
}

#define NAME_W L"ATL:%p"
#define NAME_A "ATL:%p"
REGISTER(W, WCHAR, atl_class_w, WNDCLASSEXW)
REGISTER(A, char, atl_class_a, WNDCLASSEXA)

/* The classes a module registers go with it. */
static ATOM keep_class(atl_win_module *module, ATOM atom)
{
	if (!atom)
		return 0;
	if (module->atom_count == module->atom_room)
	{
		const int room = module->atom_room ? module->atom_room * 2 : 4;
		ATOM *atoms = module->atoms ? HeapReAlloc(GetProcessHeap(), 0, module->atoms, room * sizeof(*atoms)) : atl_alloc(room * sizeof(*atoms));
		if (!atoms)
			return atom;
		module->atoms = atoms;
		module->atom_room = room;
	}
	module->atoms[module->atom_count++] = atom;
	return atom;
}

ATOM WINAPI AtlWinModuleRegisterClassExW(atl_win_module *module, const WNDCLASSEXW *about)
{
	ATOM atom;
	if (!module || !about)
		return 0;
	EnterCriticalSection(&module->lock);
	atom = keep_class(module, RegisterClassExW(about));
	LeaveCriticalSection(&module->lock);
	return atom;
}

ATOM WINAPI AtlWinModuleRegisterClassExA(atl_win_module *module, const WNDCLASSEXA *about)
{
	ATOM atom;
	if (!module || !about)
		return 0;
	EnterCriticalSection(&module->lock);
	atom = keep_class(module, RegisterClassExA(about));
	LeaveCriticalSection(&module->lock);
	return atom;
}
