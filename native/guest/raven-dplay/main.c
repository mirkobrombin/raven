/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven dplayx component: what the library exports. */
#include "lobby.h"

/* Programs of the time look at it, and nothing counts it any more. */
DWORD gdwDPlaySPRefCount;

HRESULT WINAPI DirectPlayCreate(LPGUID provider, LPDIRECTPLAY *out, IUnknown *outer)
{
	HRESULT status;
	if (!out || !provider)
		return DPERR_INVALIDPARAMS;
	*out = NULL;
	if (outer)
		return CLASS_E_NOAGGREGATION;
	if (FAILED(status = make_session(&IID_IDirectPlay, (void **)out)) || same(provider, &GUID_NULL))
		return status;
	if (FAILED(status = IDirectPlay_Initialize(*out, provider))) {
		IDirectPlay_Release(*out);
		*out = NULL;
	}
	return status;
}

HRESULT WINAPI DirectPlayEnumerateW(LPDPENUMDPCALLBACKW each, LPVOID context)
{
	GUID provider = DPSPGUID_TCPIP;
	WCHAR name[] = L"Internet TCP/IP Connection For DirectPlay";
	if (!each)
		return DPERR_INVALIDPARAMS;
	each(&provider, name, 6, 0, context);
	return DP_OK;
}

HRESULT WINAPI DirectPlayEnumerateA(LPDPENUMDPCALLBACKA each, LPVOID context)
{
	GUID provider = DPSPGUID_TCPIP;
	char name[] = "Internet TCP/IP Connection For DirectPlay";
	if (!each)
		return DPERR_INVALIDPARAMS;
	each(&provider, name, 6, 0, context);
	return DP_OK;
}

#undef DirectPlayEnumerate
HRESULT WINAPI DirectPlayEnumerate(LPDPENUMDPCALLBACKA each, LPVOID context) { return DirectPlayEnumerateA(each, context); }

static HRESULT create_lobby(REFIID iid, void **out, IUnknown *outer, const GUID *provider, const void *data, DWORD size)
{
	if (!out)
		return DPERR_INVALIDPARAMS;
	*out = NULL;
	if (outer)
		return CLASS_E_NOAGGREGATION;
	if (provider || data || size)
		return DPERR_INVALIDPARAMS;
	return make_lobby(iid, out);
}

HRESULT WINAPI DirectPlayLobbyCreateW(LPGUID provider, LPDIRECTPLAYLOBBY *out, IUnknown *outer, LPVOID data, DWORD size)
{
	return create_lobby(&IID_IDirectPlayLobby, (void **)out, outer, provider, data, size);
}

HRESULT WINAPI DirectPlayLobbyCreateA(LPGUID provider, LPDIRECTPLAYLOBBYA *out, IUnknown *outer, LPVOID data, DWORD size)
{
	return create_lobby(&IID_IDirectPlayLobbyA, (void **)out, outer, provider, data, size);
}

/* ---- classes ---- */

typedef struct {
	IClassFactory face;
	HRESULT (*make)(REFIID iid, void **out);
} factory;

static HRESULT WINAPI factory_query(IClassFactory *self, REFIID iid, void **out)
{
	if (!out)
		return E_POINTER;
	*out = same(iid, &IID_IUnknown) || same(iid, &IID_IClassFactory) ? self : NULL;
	return *out ? S_OK : E_NOINTERFACE;
}

static ULONG WINAPI factory_reference(IClassFactory *self) { return (void)self, 2; }
static ULONG WINAPI factory_release(IClassFactory *self) { return (void)self, 1; }

static HRESULT WINAPI factory_make(IClassFactory *self, IUnknown *outer, REFIID iid, void **out)
{
	if (!out)
		return E_POINTER;
	*out = NULL;
	return outer ? CLASS_E_NOAGGREGATION : CONTAINING_RECORD(self, factory, face)->make(iid, out);
}

static HRESULT WINAPI factory_lock(IClassFactory *self, BOOL lock) { return (void)self, (void)lock, S_OK; }

static IClassFactoryVtbl factory_table = {factory_query, factory_reference, factory_release, factory_make, factory_lock};
static factory sessions = {{&factory_table}, make_session}, lobbies = {{&factory_table}, make_lobby};

HRESULT WINAPI DllGetClassObject(REFCLSID identity, REFIID iid, void **out)
{
	factory *const made = same(identity, &CLSID_DirectPlay) ? &sessions : same(identity, &CLSID_DirectPlayLobby) ? &lobbies : NULL;
	if (!out)
		return E_POINTER;
	*out = NULL;
	return made ? factory_query(&made->face, iid, out) : CLASS_E_CLASSNOTAVAILABLE;
}

HRESULT WINAPI DllCanUnloadNow(void) { return S_FALSE; }

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, void *reserved)
{
	(void)reserved;
	if (reason == DLL_PROCESS_ATTACH)
		DisableThreadLibraryCalls(instance);
	return TRUE;
}
