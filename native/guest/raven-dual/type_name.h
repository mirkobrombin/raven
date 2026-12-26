/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* The description of an object that has no type library: what it tells is the name of its type, which TypeName in scripts asks for. Its members
 * are found by name through IDispatch itself, so GetTypeInfoCount says there is no description of them. */
#ifndef RAVEN_DUAL_TYPE_NAME_H
#define RAVEN_DUAL_TYPE_NAME_H

#ifndef COBJMACROS
#define COBJMACROS
#endif
#include <windows.h>
#include <oleauto.h>

typedef struct {
	ITypeInfo base;
	LONG references;
	const WCHAR *name;
} type_name;

static HRESULT WINAPI type_name_QueryInterface(ITypeInfo *self, REFIID riid, void **out)
{
	*out = IsEqualGUID(riid, &IID_IUnknown) || IsEqualGUID(riid, &IID_ITypeInfo) ? self : NULL;
	if (!*out)
		return E_NOINTERFACE;
	InterlockedIncrement(&((type_name *)self)->references);
	return S_OK;
}

static ULONG WINAPI type_name_AddRef(ITypeInfo *self) { return (ULONG)InterlockedIncrement(&((type_name *)self)->references); }

static ULONG WINAPI type_name_Release(ITypeInfo *self)
{
	const LONG left = InterlockedDecrement(&((type_name *)self)->references);
	if (!left)
		HeapFree(GetProcessHeap(), 0, self);
	return (ULONG)left;
}

static HRESULT WINAPI type_name_GetTypeAttr(ITypeInfo *self, TYPEATTR **out)
{
	TYPEATTR *const made = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof *made);
	*out = made;
	if (!made)
		return E_OUTOFMEMORY;
	made->typekind = TKIND_DISPATCH;
	made->cbSizeInstance = sizeof(void *);
	made->cbAlignment = sizeof(void *);
	made->memidConstructor = made->memidDestructor = MEMBERID_NIL;
	return S_OK;
}

static void WINAPI type_name_ReleaseTypeAttr(ITypeInfo *self, TYPEATTR *given) { HeapFree(GetProcessHeap(), 0, given); }
static HRESULT WINAPI type_name_GetTypeComp(ITypeInfo *self, ITypeComp **out) { return *out = NULL, E_NOTIMPL; }
static HRESULT WINAPI type_name_GetFuncDesc(ITypeInfo *self, UINT index, FUNCDESC **out) { return *out = NULL, TYPE_E_ELEMENTNOTFOUND; }
static HRESULT WINAPI type_name_GetVarDesc(ITypeInfo *self, UINT index, VARDESC **out) { return *out = NULL, TYPE_E_ELEMENTNOTFOUND; }
static HRESULT WINAPI type_name_GetNames(ITypeInfo *self, MEMBERID id, BSTR *names, UINT room, UINT *count) { return *count = 0, TYPE_E_ELEMENTNOTFOUND; }
static HRESULT WINAPI type_name_GetRefTypeOfImplType(ITypeInfo *self, UINT index, HREFTYPE *out) { return TYPE_E_ELEMENTNOTFOUND; }
static HRESULT WINAPI type_name_GetImplTypeFlags(ITypeInfo *self, UINT index, INT *out) { return TYPE_E_ELEMENTNOTFOUND; }
static HRESULT WINAPI type_name_GetIDsOfNames(ITypeInfo *self, LPOLESTR *names, UINT count, MEMBERID *ids) { return DISP_E_UNKNOWNNAME; }

static HRESULT WINAPI type_name_Invoke(ITypeInfo *self, PVOID instance, MEMBERID id, WORD flags, DISPPARAMS *params, VARIANT *out, EXCEPINFO *info, UINT *wrong)
{
	return DISP_E_MEMBERNOTFOUND;
}

static HRESULT WINAPI type_name_GetDocumentation(ITypeInfo *self, MEMBERID id, BSTR *name, BSTR *text, DWORD *context, BSTR *help)
{
	if (text)
		*text = NULL;
	if (context)
		*context = 0;
	if (help)
		*help = NULL;
	if (!name)
		return S_OK;
	*name = id == MEMBERID_NIL ? SysAllocString(((type_name *)self)->name) : NULL;
	return id != MEMBERID_NIL ? TYPE_E_ELEMENTNOTFOUND : *name ? S_OK : E_OUTOFMEMORY;
}

static HRESULT WINAPI type_name_GetDllEntry(ITypeInfo *self, MEMBERID id, INVOKEKIND kind, BSTR *library, BSTR *name, WORD *ordinal) { return TYPE_E_ELEMENTNOTFOUND; }
static HRESULT WINAPI type_name_GetRefTypeInfo(ITypeInfo *self, HREFTYPE type, ITypeInfo **out) { return *out = NULL, TYPE_E_ELEMENTNOTFOUND; }
static HRESULT WINAPI type_name_AddressOfMember(ITypeInfo *self, MEMBERID id, INVOKEKIND kind, PVOID *out) { return *out = NULL, TYPE_E_ELEMENTNOTFOUND; }
static HRESULT WINAPI type_name_CreateInstance(ITypeInfo *self, IUnknown *outer, REFIID riid, PVOID *out) { return *out = NULL, E_NOTIMPL; }
static HRESULT WINAPI type_name_GetMops(ITypeInfo *self, MEMBERID id, BSTR *out) { return *out = NULL, TYPE_E_ELEMENTNOTFOUND; }
static HRESULT WINAPI type_name_GetContainingTypeLib(ITypeInfo *self, ITypeLib **out, UINT *index) { return *out = NULL, E_NOTIMPL; }
static void WINAPI type_name_ReleaseFuncDesc(ITypeInfo *self, FUNCDESC *given) {}
static void WINAPI type_name_ReleaseVarDesc(ITypeInfo *self, VARDESC *given) {}

static ITypeInfoVtbl type_name_vtbl = {type_name_QueryInterface, type_name_AddRef, type_name_Release, type_name_GetTypeAttr, type_name_GetTypeComp,
	type_name_GetFuncDesc, type_name_GetVarDesc, type_name_GetNames, type_name_GetRefTypeOfImplType, type_name_GetImplTypeFlags, type_name_GetIDsOfNames,
	type_name_Invoke, type_name_GetDocumentation, type_name_GetDllEntry, type_name_GetRefTypeInfo, type_name_AddressOfMember, type_name_CreateInstance,
	type_name_GetMops, type_name_GetContainingTypeLib, type_name_ReleaseTypeAttr, type_name_ReleaseFuncDesc, type_name_ReleaseVarDesc};

/* The name is kept as it is given, so it is one that lasts as long as the library. */
static HRESULT type_name_new(const WCHAR *name, UINT index, ITypeInfo **out)
{
	type_name *made;
	*out = NULL;
	if (index)
		return DISP_E_BADINDEX;
	if (!name)
		return E_NOTIMPL;
	if (!(made = HeapAlloc(GetProcessHeap(), 0, sizeof *made)))
		return E_OUTOFMEMORY;
	*made = (type_name){{&type_name_vtbl}, 1, name};
	*out = &made->base;
	return S_OK;
}

#endif
