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

ATOM WINAPI AtlWinModuleRegisterWndClassInfoW(atl_win_module *module, const atl_base_module *base, atl_class_w *info, WNDPROC *over)
{
	BOOL fresh;
	ATOM atom;
	EnterCriticalSection(&module->lock);
	fresh = !info->atom;
	atom = atl_register_W(info, base->instance, over);
	if (fresh)
		keep_class(module, atom);
	LeaveCriticalSection(&module->lock);
	return atom;
}

ATOM WINAPI AtlWinModuleRegisterWndClassInfoA(atl_win_module *module, const atl_base_module *base, atl_class_a *info, WNDPROC *over)
{
	BOOL fresh;
	ATOM atom;
	EnterCriticalSection(&module->lock);
	fresh = !info->atom;
	atom = atl_register_A(info, base->instance, over);
	if (fresh)
		keep_class(module, atom);
	LeaveCriticalSection(&module->lock);
	return atom;
}

HRESULT WINAPI AtlWinModuleTerm(atl_win_module *module, HINSTANCE instance)
{
	int index;
	if (!module)
		return E_INVALIDARG;
	if (!module->size)
		return S_OK;
	if (module->size != sizeof(*module))
		return E_INVALIDARG;
	for (index = 0; index < module->atom_count; index++)
		UnregisterClassW(MAKEINTATOM(module->atoms[index]), instance);
	if (module->atoms)
		atl_free(module->atoms);
	module->atoms = NULL;
	module->atom_count = module->atom_room = 0;
	module->list = NULL;
	DeleteCriticalSection(&module->lock);
	module->size = 0;
	return S_OK;
}

/* A printer's settings with narrow texts; what the driver keeps behind them follows. */
DEVMODEA *WINAPI AtlDevModeW2A(DEVMODEA *out, const DEVMODEW *in)
{
	const BYTE *const wide = (const BYTE *)in;
	const DWORD wide_rest = FIELD_OFFSET(DEVMODEW, dmLogPixels), narrow_rest = FIELD_OFFSET(DEVMODEA, dmLogPixels);
	DWORD rest;
	if (!in || !out)
		return NULL;
	WideCharToMultiByte(CP_ACP, 0, in->dmDeviceName, -1, (char *)out->dmDeviceName, CCHDEVICENAME, NULL, NULL);
	memcpy(&out->dmSpecVersion, &in->dmSpecVersion, FIELD_OFFSET(DEVMODEW, dmFormName) - FIELD_OFFSET(DEVMODEW, dmSpecVersion));
	WideCharToMultiByte(CP_ACP, 0, in->dmFormName, -1, (char *)out->dmFormName, CCHFORMNAME, NULL, NULL);
	rest = in->dmSize > wide_rest ? in->dmSize - wide_rest : 0;
	memcpy((BYTE *)out + narrow_rest, wide + wide_rest, rest);
	out->dmSize = (WORD)(narrow_rest + rest);
	memcpy((BYTE *)out + out->dmSize, wide + in->dmSize, in->dmDriverExtra);
	return out;
}

/* Tells the caller of an object what went wrong. A text may be the number of one in the module's resources. */
HRESULT WINAPI AtlSetErrorInfo(REFCLSID clsid, const WCHAR *text, DWORD help, const WCHAR *help_file, REFIID iid, HRESULT status, HINSTANCE module)
{
	ICreateErrorInfo *made;
	IErrorInfo *info;
	WCHAR loaded[1024], *program = NULL;
	if (IS_INTRESOURCE(text))
	{
		const UINT number = LOWORD(text);
		loaded[0] = 0;
		if (!LoadStringW(module, number, loaded, ARRAYSIZE(loaded)))
			lstrcpyW(loaded, L"Unknown error");
		text = loaded;
		if (!status)
			status = MAKE_HRESULT(3, FACILITY_ITF, number);
	}
	if (SUCCEEDED(CreateErrorInfo(&made)))
	{
		ICreateErrorInfo_SetGUID(made, iid);
		if (SUCCEEDED(ProgIDFromCLSID(clsid, &program)) && program)
			ICreateErrorInfo_SetSource(made, program);
		CoTaskMemFree(program);
		if (help && help_file)
		{
			ICreateErrorInfo_SetHelpContext(made, help);
			ICreateErrorInfo_SetHelpFile(made, (WCHAR *)help_file);
		}
		ICreateErrorInfo_SetDescription(made, (WCHAR *)text);
		if (SUCCEEDED(ICreateErrorInfo_QueryInterface(made, &IID_IErrorInfo, (void **)&info)))
		{
			SetErrorInfo(0, info);
			IErrorInfo_Release(info);
		}
		ICreateErrorInfo_Release(made);
	}
	return status ? status : DISP_E_EXCEPTION;
}
