/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven msado15 component: the object all others begin with, with the members of IUnknown, of IDispatch by the type library this file
 * carries, and of ISupportErrorInfo. */
#include "ado.h"

static ITypeLib *type_library;
static struct {
	const IID *iid;
	ITypeInfo *info;
} infos[24];

static HRESULT find_info(const IID *iid, ITypeInfo **out)
{
	HRESULT status;
	int index;
	for (index = 0; index < (int)ARRAYSIZE(infos) && infos[index].iid; ++index)
		if (infos[index].iid == iid && infos[index].info) {
			*out = infos[index].info;
			ITypeInfo_AddRef(*out);
			return S_OK;
		}
	if (!type_library) {
		WCHAR path[MAX_PATH];
		ITypeLib *library;
		if (!GetModuleFileNameW(module, path, MAX_PATH))
			return E_FAIL;
		if (FAILED(status = LoadTypeLibEx(path, REGKIND_NONE, &library)))
			return status;
		if (InterlockedCompareExchangePointer((void **)&type_library, library, NULL))
			ITypeLib_Release(library);
	}
	if (FAILED(status = ITypeLib_GetTypeInfoOfGuid(type_library, iid, out)))
		return status;
	for (index = 0; index < (int)ARRAYSIZE(infos); ++index)
		if (!InterlockedCompareExchangePointer((void **)&infos[index].iid, (void *)iid, NULL)) {
			ITypeInfo_AddRef(*out);
			infos[index].info = *out;
			break;
		}
	return S_OK;
}

void release_types(void)
{
	int index;
	for (index = 0; index < (int)ARRAYSIZE(infos); ++index)
		if (infos[index].info)
			ITypeInfo_Release(infos[index].info);
	ZeroMemory(infos, sizeof infos);
	if (type_library)
		ITypeLib_Release(type_library);
	type_library = NULL;
}

static HRESULT WINAPI support_QueryInterface(ISupportErrorInfo *face, REFIID riid, void **out)
{
	return object_query(CONTAINING_RECORD(face, object, support), riid, out);
}

static ULONG WINAPI support_AddRef(ISupportErrorInfo *face) { return object_add(CONTAINING_RECORD(face, object, support)); }

static ULONG WINAPI support_Release(ISupportErrorInfo *face) { return object_drop(CONTAINING_RECORD(face, object, support)); }

static HRESULT WINAPI support_InterfaceSupportsErrorInfo(ISupportErrorInfo *face, REFIID riid)
{
	const object *const self = CONTAINING_RECORD(face, object, support);
	int index;
	for (index = 0; index < (int)ARRAYSIZE(self->is->iids) && self->is->iids[index]; ++index)
		if (IsEqualGUID(riid, self->is->iids[index]))
			return S_OK;
	return S_FALSE;
}

static ISupportErrorInfoVtbl support_methods = {support_QueryInterface, support_AddRef, support_Release, support_InterfaceSupportsErrorInfo};

void object_start(object *self, const void *methods, const kind *is, object *owner)
{
	self->face.lpVtbl = (IDispatchVtbl *)methods;
	self->support.lpVtbl = &support_methods;
	self->is = is;
	self->owner = owner;
	self->references = owner ? 0 : 1;
	if (!owner)
		InterlockedIncrement(&objects);
}
