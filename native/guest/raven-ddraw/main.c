/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 *
 * What ddraw.dll exports. */
#include "directdraw.h"

/* The one display there is, by its own identifier, by none, or by the two that ask for a card or for none. */
static BOOL known_display(const GUID *id) { return !id || id == (const GUID *)DDCREATE_HARDWAREONLY || id == (const GUID *)DDCREATE_EMULATIONONLY; }

EXPORT HRESULT WINAPI DirectDrawCreate(GUID *id, IDirectDraw **out, IUnknown *outer)
{
	if (!out)
		return DDERR_INVALIDPARAMS;
	*out = NULL;
	if (outer)
		return CLASS_E_NOAGGREGATION;
	return known_display(id) ? make_draw(FACE_1, (void **)out) : DDERR_INVALIDDIRECTDRAWGUID;
}

EXPORT HRESULT WINAPI DirectDrawCreateEx(GUID *id, void **out, REFIID iid, IUnknown *outer)
{
	if (!out)
		return DDERR_INVALIDPARAMS;
	*out = NULL;
	if (outer)
		return CLASS_E_NOAGGREGATION;
	if (!IsEqualIID(iid, &IID_IDirectDraw7))
		return DDERR_INVALIDPARAMS;
	if (!known_display(id))
		return DDERR_INVALIDDIRECTDRAWGUID;
	const HRESULT status = make_draw(FACE_7, out);
	if (SUCCEEDED(status))
		draw_of(*out)->modern = TRUE;
	return status;
}

EXPORT HRESULT WINAPI DirectDrawCreateClipper(DWORD flags, IDirectDrawClipper **out, IUnknown *outer) { return outer ? CLASS_E_NOAGGREGATION : make_clipper(flags, out); }

EXPORT HRESULT WINAPI DirectDrawEnumerateA(LPDDENUMCALLBACKA tell, void *context)
{
	if (!tell)
		return DDERR_INVALIDPARAMS;
	tell(NULL, (char *)"Primary Display Driver", (char *)"display", context);
	return DD_OK;
}
EXPORT HRESULT WINAPI DirectDrawEnumerateExA(LPDDENUMCALLBACKEXA tell, void *context, DWORD flags)
{
	if (!tell || flags & ~(DDENUM_ATTACHEDSECONDARYDEVICES | DDENUM_DETACHEDSECONDARYDEVICES | DDENUM_NONDISPLAYDEVICES))
		return DDERR_INVALIDPARAMS;
	tell(NULL, (char *)"Primary Display Driver", (char *)"display", context, NULL);
	return DD_OK;
}
/* The wide forms were never made. */
EXPORT HRESULT WINAPI DirectDrawEnumerateW(LPDDENUMCALLBACKW tell, void *context) { return DDERR_UNSUPPORTED; }
EXPORT HRESULT WINAPI DirectDrawEnumerateExW(LPDDENUMCALLBACKEXW tell, void *context, DWORD flags) { return DDERR_UNSUPPORTED; }

EXPORT HRESULT WINAPI GetSurfaceFromDC(HDC dc, IDirectDrawSurface **out, HDC *device)
{
	if (!out)
		return DDERR_INVALIDPARAMS;
	ENTER;
	surface *const found = surface_of_dc(NULL, dc);
	*out = found ? surface_face(found, FACE_1) : NULL;
	if (device)
		*device = found ? dc : NULL;
	ANSWER(found ? DD_OK : DDERR_NOTFOUND);
}
/* The commands of an execute buffer that nobody knows. */
EXPORT HRESULT WINAPI D3DParseUnknownCommand(void *command, void **next)
{
	enum { unparsed = (int)0x88760bb8 };
	return unparsed;
}

EXPORT void WINAPI AcquireDDThreadLock(void) { ENTER; }
EXPORT void WINAPI ReleaseDDThreadLock(void) { LEAVE; }
EXPORT HRESULT WINAPI SetAppCompatData(DWORD kind, DWORD value) { return DD_OK; }

/* ---- classes ---- */

typedef struct {
	IClassFactory face;
	LONG held;
	BOOL clipper;
} factory;

static HRESULT WINAPI factory_query(IClassFactory *self, REFIID iid, void **out)
{
	*out = IsEqualIID(iid, &IID_IUnknown) || IsEqualIID(iid, &IID_IClassFactory) ? self : NULL;
	if (!*out)
		return E_NOINTERFACE;
	IClassFactory_AddRef(self);
	return S_OK;
}
static ULONG WINAPI factory_reference(IClassFactory *self) { return InterlockedIncrement(&((factory *)self)->held); }
static ULONG WINAPI factory_release(IClassFactory *self)
{
	const LONG left = InterlockedDecrement(&((factory *)self)->held);
	if (!left)
		release(self);
	return left;
}
static HRESULT WINAPI factory_create(IClassFactory *self, IUnknown *outer, REFIID iid, void **out)
{
	IUnknown *made = NULL;
	if (!out)
		return E_POINTER;
	*out = NULL;
	if (outer)
		return CLASS_E_NOAGGREGATION;
	HRESULT status = ((factory *)self)->clipper ? make_clipper(0, (IDirectDrawClipper **)&made) : make_draw(FACE_1, (void **)&made);
	if (FAILED(status))
		return status;
	status = IUnknown_QueryInterface(made, iid, out);
	IUnknown_Release(made);
	return status;
}
static HRESULT WINAPI factory_lock(IClassFactory *self, WINBOOL lock) { return S_OK; }

static IClassFactoryVtbl factory_table = {factory_query, factory_reference, factory_release, factory_create, factory_lock};

EXPORT HRESULT WINAPI DllGetClassObject(REFCLSID id, REFIID iid, void **out)
{
	const BOOL clipper = IsEqualGUID(id, &CLSID_DirectDrawClipper);
	*out = NULL;
	if (!clipper && !IsEqualGUID(id, &CLSID_DirectDraw) && !IsEqualGUID(id, &CLSID_DirectDraw7))
		return CLASS_E_CLASSNOTAVAILABLE;
	factory *const made = grab(sizeof *made);
	if (!made)
		return E_OUTOFMEMORY;
	*made = (factory){{&factory_table}, 1, clipper};
	const HRESULT status = factory_query(&made->face, iid, out);
	factory_release(&made->face);
	return status;
}
EXPORT HRESULT WINAPI DllCanUnloadNow(void) { return S_FALSE; }

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, void *reserved)
{
	if (reason == DLL_PROCESS_ATTACH) {
		InitializeCriticalSection(&whole);
		DisableThreadLibraryCalls(instance);
	}
	return TRUE;
}
