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
