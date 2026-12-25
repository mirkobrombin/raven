/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven shell automation component: the classes for COM, and the list of the windows of Explorer. The host has its own file manager, so that list
 * only holds what programs put into it themselves. */
#include <initguid.h>
#include "shelldisp.h"

typedef struct {
	thing base;
} windows;

static struct {
	IDispatch *object;
	LONG window;
} registered[32];

static HRESULT WINAPI windows_Count(windows *self, LONG *out)
{
	int index;
	if (!out)
		return E_INVALIDARG;
	*out = 0;
	for (index = 0; index < (int)ARRAYSIZE(registered); ++index)
		*out += registered[index].object != NULL;
	return S_OK;
}

static HRESULT WINAPI windows_Item(windows *self, VARIANT which, IDispatch **out)
{
	LONG wanted = given_number(&which, 0);
	int index;
	if (!out)
		return E_INVALIDARG;
	*out = NULL;
	for (index = 0; index < (int)ARRAYSIZE(registered); ++index)
		if (registered[index].object && !wanted--) {
			*out = registered[index].object;
			IDispatch_AddRef(*out);
			return S_OK;
		}
	return S_FALSE;
}

static HRESULT WINAPI windows_NewEnum(windows *self, IUnknown **out)
{
	IDispatch **const all = allocate((ARRAYSIZE(registered) + 1) * sizeof *all);
	int index, count = 0;
	if (!all)
		return E_OUTOFMEMORY;
	for (index = 0; index < (int)ARRAYSIZE(registered); ++index)
		if (registered[index].object) {
			all[count] = registered[index].object;
			IDispatch_AddRef(all[count]);
			++count;
		}
	return list_objects(all, count, out);
}

static HRESULT WINAPI windows_Register(windows *self, IDispatch *object, LONG window, int kind, LONG *cookie)
{
	int index;
	if (!cookie)
		return E_INVALIDARG;
	*cookie = 0;
	for (index = 0; index < (int)ARRAYSIZE(registered); ++index)
		if (!registered[index].object && !registered[index].window) {
			if ((registered[index].object = object))
				IDispatch_AddRef(object);
			registered[index].window = window ? window : -1;
			*cookie = index + 1;
			return S_OK;
		}
	return E_OUTOFMEMORY;
}

static HRESULT WINAPI windows_RegisterPending(windows *self, LONG thread, VARIANT *where, VARIANT *root, int kind, LONG *cookie)
{
	return windows_Register(self, NULL, -1, kind, cookie);
}

static HRESULT WINAPI windows_Revoke(windows *self, LONG cookie)
{
	IDispatch *object;
	if (cookie < 1 || cookie > (LONG)ARRAYSIZE(registered) || !registered[cookie - 1].window)
		return S_FALSE;
	object = registered[cookie - 1].object;
	registered[cookie - 1].object = NULL;
	registered[cookie - 1].window = 0;
	if (object)
		IDispatch_Release(object);
	return S_OK;
}

static HRESULT WINAPI windows_OnNavigate(windows *self, LONG cookie, VARIANT *where) { return S_OK; }
static HRESULT WINAPI windows_OnActivated(windows *self, LONG cookie, VARIANT_BOOL active) { return S_OK; }
