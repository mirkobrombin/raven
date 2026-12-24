/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven dmime component: the classes that programs make. */
#include "play.h"

static const struct {
	const CLSID *identity;
	HRESULT (*make)(REFIID iid, void **out);
} classes[] = {
	{&CLSID_DirectMusic, new_music},
	{&CLSID_DirectMusicCollection, new_collection},
	{&CLSID_DirectMusicLoader, new_loader},
	{&CLSID_DirectMusicPerformance, new_performance},
	{&CLSID_DirectMusicSegment, new_segment},
	{&CLSID_DirectMusicGraph, new_graph},
	{&CLSID_DirectMusicBand, new_band},
	{&CLSID_DirectSoundWave, new_wave},
	{&CLSID_DirectMusicStyle, new_style},
	{&CLSID_DirectMusicChordMap, new_chord_map},
	{&CLSID_DirectMusicContainer, new_container},
	{&CLSID_DirectMusicAudioPathConfig, new_config},
};

HRESULT make(REFCLSID identity, REFIID iid, void **out)
{
	DWORD index;
	*out = NULL;
	for (index = 0; index < sizeof classes / sizeof *classes; ++index)
		if (same(identity, classes[index].identity))
			return classes[index].make(iid, out);
	return new_track(identity, iid, out);
}

/* ---- IClassFactory ---- */

typedef struct {
	IClassFactory face;
	LONG references;
	CLSID identity;
} factory;

static factory *of_factory(IClassFactory *self) { return CONTAINING_RECORD(self, factory, face); }

static HRESULT WINAPI factory_query(IClassFactory *self, REFIID iid, void **out)
{
	if (!out)
		return E_POINTER;
	if (!same(iid, &IID_IUnknown) && !same(iid, &IID_IClassFactory)) {
		*out = NULL;
		return E_NOINTERFACE;
	}
	IClassFactory_AddRef(self);
	*out = self;
	return S_OK;
}

static ULONG WINAPI factory_reference(IClassFactory *self) { return InterlockedIncrement(&of_factory(self)->references); }

static ULONG WINAPI factory_release(IClassFactory *self)
{
	const ULONG left = InterlockedDecrement(&of_factory(self)->references);
	if (!left)
		LocalFree(of_factory(self));
	return left;
}

static HRESULT WINAPI factory_make(IClassFactory *self, IUnknown *outer, REFIID iid, void **out)
{
	if (!out)
		return E_POINTER;
	*out = NULL;
	return outer ? CLASS_E_NOAGGREGATION : make(&of_factory(self)->identity, iid, out);
}

static HRESULT WINAPI factory_lock(IClassFactory *self, BOOL lock)
{
	(void)self, (void)lock;
	return S_OK;
}

static IClassFactoryVtbl factory_table = {factory_query, factory_reference, factory_release, factory_make, factory_lock};
