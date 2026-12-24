/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven dpnet component: what the library exports, and the identities that it knows. */
#define INITGUID
#include "session.h"

static HRESULT make_peer(REFIID iid, void **out) { return make_session(IS_PEER, iid, out); }
static HRESULT make_client(REFIID iid, void **out) { return make_session(IS_CLIENT, iid, out); }
static HRESULT make_server(REFIID iid, void **out) { return make_session(IS_SERVER, iid, out); }

typedef struct {
	IClassFactory face;
	const CLSID *identity;
	const IID *made;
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
static factory factories[] = {
	{{&factory_table}, &CLSID_DirectPlay8Peer, &IID_IDirectPlay8Peer, make_peer},
	{{&factory_table}, &CLSID_DirectPlay8Client, &IID_IDirectPlay8Client, make_client},
	{{&factory_table}, &CLSID_DirectPlay8Server, &IID_IDirectPlay8Server, make_server},
	{{&factory_table}, &CLSID_DirectPlay8ThreadPool, &IID_IDirectPlay8ThreadPool, make_pool},
	{{&factory_table}, &CLSID_DirectPlay8Address, &IID_IDirectPlay8Address, make_address},
	{{&factory_table}, &CLSID_DirectPlay8LobbyClient, &IID_IDirectPlay8LobbyClient, make_lobby_client},
	{{&factory_table}, &CLSID_DirectPlay8LobbiedApplication, &IID_IDirectPlay8LobbiedApplication, make_lobbied},
};

HRESULT WINAPI DllGetClassObject(REFCLSID identity, REFIID iid, void **out)
{
	DWORD index;
	if (!out)
		return E_POINTER;
	*out = NULL;
	for (index = 0; index < sizeof factories / sizeof *factories; ++index)
		if (same(identity, factories[index].identity))
			return factory_query(&factories[index].face, iid, out);
	return CLASS_E_CLASSNOTAVAILABLE;
}

HRESULT WINAPI DllCanUnloadNow(void) { return S_FALSE; }

/* The object that has the interface. */
static HRESULT create(const GUID *iid, void **out, IUnknown *outer)
{
	DWORD index;
	if (!iid || !out)
		return DPNERR_INVALIDPARAM;
	*out = NULL;
	if (outer)
		return DPNERR_INVALIDPARAM;
	for (index = 0; index < sizeof factories / sizeof *factories; ++index)
		if (same(iid, factories[index].made))
			return factories[index].make(iid, out);
	return DPNERR_NOINTERFACE;
}

HRESULT WINAPI DirectPlay8Create(const GUID *iid, void **out, IUnknown *outer) { return create(iid, out, outer); }
HRESULT WINAPI DirectPlay8AddressCreate(const GUID *iid, void **out, IUnknown *outer) { return create(iid, out, outer); }
HRESULT WINAPI DirectPlay8LobbyCreate(const GUID *iid, void **out, IUnknown *outer) { return create(iid, out, outer); }

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, void *reserved)
{
	(void)reserved;
	if (reason == DLL_PROCESS_ATTACH)
		DisableThreadLibraryCalls(instance);
	return TRUE;
}
