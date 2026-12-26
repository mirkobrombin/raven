/* SPDX-License-Identifier: MIT */
#include "typeinfo.h"

/* The type information of a script, which both engines give for their own procedures and variables. It is a copy of what the script had
 * when it was asked for. */

/* The interface and the library have the same identifiers in both languages. */
static const GUID interface_id = {0xc59c6b12, 0xf6c1, 0x11cf, {0x88, 0x35, 0x00, 0xa0, 0xc9, 0x11, 0xe8, 0xb2}};
static const GUID library_id = {0xc59c6b11, 0xf6c1, 0x11cf, {0x88, 0x35, 0x00, 0xa0, 0xc9, 0x11, 0xe8, 0xb2}};

/* The reference that stands for IDispatch, which the interface goes on from. */
#define BASE_REFERENCE 1

typedef struct {
	ITypeInfo ITypeInfo_iface;
	/* The library that holds this interface alone; it lives and dies with it. */
	ITypeLib ITypeLib_iface;
	LONG refs;
	const script_language *language;
	script_member *members;
	UINT count, functions;
} script_info;

static script_info *info_impl(ITypeInfo *iface) { return CONTAINING_RECORD(iface, script_info, ITypeInfo_iface); }
static script_info *library_impl(ITypeLib *iface) { return CONTAINING_RECORD(iface, script_info, ITypeLib_iface); }

static void *zeroed(SIZE_T size) { return HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, size ? size : 1); }
static void freed(void *block) { if (block) HeapFree(GetProcessHeap(), 0, block); }

/* The functions come first, then the variables. */
static const script_member *member_of(const script_info *self, MEMBERID id)
{
	for (UINT index = 0; index < self->count; index++)
		if (self->members[index].id == id)
			return &self->members[index];
	return NULL;
}

static HRESULT WINAPI info_QueryInterface(ITypeInfo *iface, REFIID riid, void **out)
{
	*out = IsEqualIID(riid, &IID_IUnknown) || IsEqualIID(riid, &IID_ITypeInfo) ? iface : NULL;
	if (!*out)
		return E_NOINTERFACE;
	ITypeInfo_AddRef(iface);
	return S_OK;
}

static ULONG WINAPI info_AddRef(ITypeInfo *iface) { return InterlockedIncrement(&info_impl(iface)->refs); }

static void info_free(script_info *self)
{
	for (UINT index = 0; self->members && index < self->count; index++) {
		script_member *const member = &self->members[index];
		SysFreeString((BSTR)member->name);
		for (UINT which = 0; member->params && which < member->param_count; which++)
			SysFreeString(member->params[which]);
		freed((void *)member->params);
	}
	freed(self->members);
	freed(self);
}

static ULONG WINAPI info_Release(ITypeInfo *iface)
{
	script_info *const self = info_impl(iface);
	const LONG refs = InterlockedDecrement(&self->refs);
	if (!refs)
		info_free(self);
	return refs;
}

static HRESULT WINAPI info_GetTypeAttr(ITypeInfo *iface, TYPEATTR **out)
{
	script_info *const self = info_impl(iface);
	if (!out)
		return E_INVALIDARG;
	TYPEATTR *const attributes = *out = zeroed(sizeof(TYPEATTR));
	if (!attributes)
		return E_OUTOFMEMORY;
	attributes->guid = interface_id;
	attributes->lcid = LOCALE_USER_DEFAULT;
	attributes->memidConstructor = attributes->memidDestructor = MEMBERID_NIL;
	attributes->cbSizeInstance = sizeof(void *);
	attributes->typekind = TKIND_DISPATCH;
	attributes->cFuncs = (WORD)self->functions;
	attributes->cVars = (WORD)(self->count - self->functions);
	attributes->cImplTypes = 1;
	attributes->wTypeFlags = TYPEFLAG_FDISPATCHABLE;
	attributes->wMajorVerNum = info_impl(iface)->language->major;
	attributes->wMinorVerNum = info_impl(iface)->language->minor;
	attributes->cbSizeVft = 7 * sizeof(void *);
	attributes->cbAlignment = sizeof(void *);
	return S_OK;
}

static HRESULT WINAPI info_GetTypeComp(ITypeInfo *iface, ITypeComp **out)
{
	*out = NULL;
	return E_NOTIMPL;
}

static HRESULT WINAPI info_GetFuncDesc(ITypeInfo *iface, UINT index, FUNCDESC **out)
{
	script_info *const self = info_impl(iface);
	if (!out)
		return E_INVALIDARG;
	*out = NULL;
	if (index >= self->functions)
		return TYPE_E_ELEMENTNOTFOUND;
	const script_member *const member = &self->members[index];
	FUNCDESC *const function = zeroed(sizeof(FUNCDESC) + member->param_count * sizeof(ELEMDESC));
	if (!function)
		return E_OUTOFMEMORY;
	function->memid = member->id;
	function->funckind = FUNC_DISPATCH;
	function->invkind = INVOKE_FUNC;
	function->callconv = CC_STDCALL;
	function->cParams = (SHORT)member->param_count;
	function->elemdescFunc.tdesc.vt = member->returns ? VT_VARIANT : VT_VOID;
	if (member->param_count)
		function->lprgelemdescParam = (ELEMDESC *)(function + 1);
	for (UINT which = 0; which < member->param_count; which++)
		function->lprgelemdescParam[which].tdesc.vt = VT_VARIANT;
	*out = function;
	return S_OK;
}

static HRESULT WINAPI info_GetVarDesc(ITypeInfo *iface, UINT index, VARDESC **out)
{
	script_info *const self = info_impl(iface);
	if (!out)
		return E_INVALIDARG;
	*out = NULL;
	if (index >= self->count - self->functions)
		return TYPE_E_ELEMENTNOTFOUND;
	VARDESC *const variable = *out = zeroed(sizeof(VARDESC));
	if (!variable)
		return E_OUTOFMEMORY;
	variable->memid = self->members[self->functions + index].id;
	variable->varkind = VAR_DISPATCH;
	variable->elemdescVar.tdesc.vt = VT_VARIANT;
	return S_OK;
}

static HRESULT WINAPI info_GetNames(ITypeInfo *iface, MEMBERID id, BSTR *names, UINT room, UINT *count)
{
	const script_member *const member = member_of(info_impl(iface), id);
	if (!names || !count)
		return E_INVALIDARG;
	*count = 0;
	if (!member)
		return TYPE_E_ELEMENTNOTFOUND;
	if (!room)
		return S_OK;
	names[0] = SysAllocString(member->name);
	UINT which = 0;
	for (; which < member->param_count && which + 1 < room; which++)
		names[which + 1] = SysAllocString(member->params[which]);
	*count = which + 1;
	return S_OK;
}

static HRESULT WINAPI info_GetRefTypeOfImplType(ITypeInfo *iface, UINT index, HREFTYPE *out)
{
	if (index)
		return TYPE_E_ELEMENTNOTFOUND;
	*out = BASE_REFERENCE;
	return S_OK;
}

static HRESULT WINAPI info_GetImplTypeFlags(ITypeInfo *iface, UINT index, INT *flags)
{
	if (index)
		return TYPE_E_ELEMENTNOTFOUND;
	*flags = 0;
	return S_OK;
}

/* The first name is a member's, the others its parameters'. */
static HRESULT WINAPI info_GetIDsOfNames(ITypeInfo *iface, LPOLESTR *names, UINT count, MEMBERID *ids)
{
	script_info *const self = info_impl(iface);
	HRESULT result = S_OK;
	if (!names || !count || !ids)
		return E_INVALIDARG;
	for (UINT which = 0; which < count; which++)
		ids[which] = MEMBERID_NIL;
	for (UINT index = 0; index < self->count; index++) {
		const script_member *const member = &self->members[index];
		if (lstrcmpiW(member->name, names[0]))
			continue;
		ids[0] = member->id;
		for (UINT which = 1; which < count; which++) {
			for (UINT place = 0; place < member->param_count && ids[which] == MEMBERID_NIL; place++)
				if (!lstrcmpiW(member->params[place], names[which]))
					ids[which] = (MEMBERID)place;
			if (ids[which] == MEMBERID_NIL)
				result = DISP_E_UNKNOWNNAME;
		}
		return result;
	}
	return DISP_E_UNKNOWNNAME;
}

/* The members have no place in a table to be called through; the script's own dispatch calls them. */
static HRESULT WINAPI info_Invoke(ITypeInfo *iface, PVOID object, MEMBERID id, WORD flags, DISPPARAMS *params, VARIANT *result, EXCEPINFO *problem, UINT *wrong)
{
	return DISP_E_MEMBERNOTFOUND;
}

static HRESULT WINAPI info_GetDocumentation(ITypeInfo *iface, MEMBERID id, BSTR *name, BSTR *text, DWORD *context, BSTR *file)
{
	const script_member *const member = member_of(info_impl(iface), id);
	if (name)
		*name = NULL;
	if (text)
		*text = NULL;
	if (context)
		*context = 0;
	if (file)
		*file = NULL;
	if (id != MEMBERID_NIL && !member)
		return TYPE_E_ELEMENTNOTFOUND;
	if (name)
		*name = SysAllocString(member ? member->name : info_impl(iface)->language->interface_name);
	return S_OK;
}

static HRESULT WINAPI info_GetDllEntry(ITypeInfo *iface, MEMBERID id, INVOKEKIND kind, BSTR *library, BSTR *name, WORD *ordinal) { return TYPE_E_BADMODULEKIND; }

static HRESULT WINAPI info_GetRefTypeInfo(ITypeInfo *iface, HREFTYPE reference, ITypeInfo **out)
{
	ITypeLib *automation;
	*out = NULL;
	if (reference != BASE_REFERENCE)
		return TYPE_E_ELEMENTNOTFOUND;
	HRESULT hr = LoadTypeLib(L"stdole2.tlb", &automation);
	if (FAILED(hr))
		return hr;
	hr = ITypeLib_GetTypeInfoOfGuid(automation, &IID_IDispatch, out);
	ITypeLib_Release(automation);
	return hr;
}

static HRESULT WINAPI info_AddressOfMember(ITypeInfo *iface, MEMBERID id, INVOKEKIND kind, PVOID *out) { return TYPE_E_BADMODULEKIND; }
static HRESULT WINAPI info_CreateInstance(ITypeInfo *iface, IUnknown *outer, REFIID riid, PVOID *out) { return TYPE_E_BADMODULEKIND; }

static HRESULT WINAPI info_GetMops(ITypeInfo *iface, MEMBERID id, BSTR *out)
{
	*out = NULL;
	return S_OK;
}

static HRESULT WINAPI info_GetContainingTypeLib(ITypeInfo *iface, ITypeLib **out, UINT *index)
{
	if (index)
		*index = 0;
	if (out) {
		*out = &info_impl(iface)->ITypeLib_iface;
		ITypeInfo_AddRef(iface);
	}
	return S_OK;
}

static void WINAPI info_ReleaseTypeAttr(ITypeInfo *iface, TYPEATTR *attributes) { freed(attributes); }
static void WINAPI info_ReleaseFuncDesc(ITypeInfo *iface, FUNCDESC *function) { freed(function); }
static void WINAPI info_ReleaseVarDesc(ITypeInfo *iface, VARDESC *variable) { freed(variable); }

static ITypeInfoVtbl info_vtbl = {
	info_QueryInterface, info_AddRef, info_Release, info_GetTypeAttr, info_GetTypeComp, info_GetFuncDesc, info_GetVarDesc, info_GetNames,
	info_GetRefTypeOfImplType, info_GetImplTypeFlags, info_GetIDsOfNames, info_Invoke, info_GetDocumentation, info_GetDllEntry,
	info_GetRefTypeInfo, info_AddressOfMember, info_CreateInstance, info_GetMops, info_GetContainingTypeLib, info_ReleaseTypeAttr,
	info_ReleaseFuncDesc, info_ReleaseVarDesc,
};

/* The library. */

static HRESULT WINAPI library_QueryInterface(ITypeLib *iface, REFIID riid, void **out)
{
	*out = IsEqualIID(riid, &IID_IUnknown) || IsEqualIID(riid, &IID_ITypeLib) ? iface : NULL;
	if (!*out)
		return E_NOINTERFACE;
	ITypeLib_AddRef(iface);
	return S_OK;
}

static ULONG WINAPI library_AddRef(ITypeLib *iface) { return ITypeInfo_AddRef(&library_impl(iface)->ITypeInfo_iface); }
static ULONG WINAPI library_Release(ITypeLib *iface) { return ITypeInfo_Release(&library_impl(iface)->ITypeInfo_iface); }
static UINT WINAPI library_GetTypeInfoCount(ITypeLib *iface) { return 1; }

static HRESULT WINAPI library_GetTypeInfo(ITypeLib *iface, UINT index, ITypeInfo **out)
{
	*out = index ? NULL : &library_impl(iface)->ITypeInfo_iface;
	if (index)
		return TYPE_E_ELEMENTNOTFOUND;
	ITypeInfo_AddRef(*out);
	return S_OK;
}

static HRESULT WINAPI library_GetTypeInfoType(ITypeLib *iface, UINT index, TYPEKIND *kind)
{
	if (index)
		return TYPE_E_ELEMENTNOTFOUND;
	*kind = TKIND_DISPATCH;
	return S_OK;
}

static HRESULT WINAPI library_GetTypeInfoOfGuid(ITypeLib *iface, REFGUID guid, ITypeInfo **out)
{
	return library_GetTypeInfo(iface, !IsEqualGUID(guid, &interface_id), out);
}

static HRESULT WINAPI library_GetLibAttr(ITypeLib *iface, TLIBATTR **out)
{
	TLIBATTR *const attributes = *out = zeroed(sizeof(TLIBATTR));
	if (!attributes)
		return E_OUTOFMEMORY;
	attributes->guid = library_id;
	attributes->lcid = LOCALE_USER_DEFAULT;
	attributes->syskind = sizeof(void *) == 8 ? SYS_WIN64 : SYS_WIN32;
	attributes->wMajorVerNum = library_impl(iface)->language->major;
	attributes->wMinorVerNum = library_impl(iface)->language->minor;
	return S_OK;
}

static HRESULT WINAPI library_GetTypeComp(ITypeLib *iface, ITypeComp **out)
{
	*out = NULL;
	return E_NOTIMPL;
}

static HRESULT WINAPI library_GetDocumentation(ITypeLib *iface, INT index, BSTR *name, BSTR *text, DWORD *context, BSTR *file)
{
	script_info *const self = library_impl(iface);
	if (index != -1)
		return index ? TYPE_E_ELEMENTNOTFOUND : ITypeInfo_GetDocumentation(&self->ITypeInfo_iface, MEMBERID_NIL, name, text, context, file);
	if (name)
		*name = SysAllocString(self->language->library_name);
	if (text)
		*text = NULL;
	if (context)
		*context = 0;
	if (file)
		*file = NULL;
	return S_OK;
}

/* A name found is given back as it was declared. */
static BOOL declared(script_info *self, LPOLESTR name, MEMBERID *id)
{
	*id = MEMBERID_NIL;
	if (!lstrcmpiW(name, self->language->interface_name)) {
		memcpy(name, self->language->interface_name, lstrlenW(name) * sizeof(WCHAR));
		return TRUE;
	}
	for (UINT index = 0; index < self->count; index++)
		if (!lstrcmpiW(name, self->members[index].name)) {
			memcpy(name, self->members[index].name, lstrlenW(name) * sizeof(WCHAR));
			*id = self->members[index].id;
			return TRUE;
		}
	return FALSE;
}

static HRESULT WINAPI library_IsName(ITypeLib *iface, LPOLESTR name, ULONG hash, BOOL *found)
{
	MEMBERID id;
	*found = declared(library_impl(iface), name, &id);
	return S_OK;
}

static HRESULT WINAPI library_FindName(ITypeLib *iface, LPOLESTR name, ULONG hash, ITypeInfo **infos, MEMBERID *ids, USHORT *count)
{
	script_info *const self = library_impl(iface);
	MEMBERID id;
	const USHORT room = *count;
	*count = 0;
	if (!room || !declared(self, name, &id))
		return S_OK;
	infos[0] = &self->ITypeInfo_iface;
	ITypeInfo_AddRef(infos[0]);
	ids[0] = id;
	*count = 1;
	return S_OK;
}

static void WINAPI library_ReleaseTLibAttr(ITypeLib *iface, TLIBATTR *attributes) { freed(attributes); }

static ITypeLibVtbl library_vtbl = {
	library_QueryInterface, library_AddRef, library_Release, library_GetTypeInfoCount, library_GetTypeInfo, library_GetTypeInfoType,
	library_GetTypeInfoOfGuid, library_GetLibAttr, library_GetTypeComp, library_GetDocumentation, library_IsName, library_FindName,
	library_ReleaseTLibAttr,
};

ITypeInfo *script_type_info(const script_language *language, const script_member *members, UINT count)
{
	script_info *const self = zeroed(sizeof(script_info));
	if (!self)
		return NULL;
	self->ITypeInfo_iface.lpVtbl = &info_vtbl;
	self->ITypeLib_iface.lpVtbl = &library_vtbl;
	self->language = language;
	self->refs = 1;
	self->members = zeroed(count * sizeof(script_member));
	if (!self->members) {
		freed(self);
		return NULL;
	}
	for (int variables = 0; variables < 2; variables++)
		for (UINT index = 0; index < count; index++) {
			if (members[index].variable != variables)
				continue;
			script_member *const member = &self->members[self->count++];
			*member = members[index];
			member->name = SysAllocString(members[index].name);
			WCHAR **const names = zeroed(member->param_count * sizeof(WCHAR *));
			for (UINT which = 0; names && which < member->param_count; which++)
				names[which] = SysAllocString(language->params_named ? members[index].params[which] : L"");
			member->params = names;
			if (!names)
				member->param_count = 0;
			self->functions += !variables;
		}
	return &self->ITypeInfo_iface;
}
