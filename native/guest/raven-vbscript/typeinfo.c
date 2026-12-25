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
