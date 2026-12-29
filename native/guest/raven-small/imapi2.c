/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* imapi2.dll: the list of the drives that burn discs, which is empty. Programs that export to a disc make it and then tell their user that
 * there is no drive. */
#define COBJMACROS
#include <windows.h>
#include <oleauto.h>

#define EXPORT __declspec(dllexport)

static const CLSID master_class = {0x2735412e, 0x7f64, 0x5b0f, {0x8f, 0x00, 0x5d, 0x77, 0xaf, 0xbe, 0x26, 0x1e}};
static const IID master_iid = {0x27354130, 0x7f64, 0x5b0f, {0x8f, 0x00, 0x5d, 0x77, 0xaf, 0xbe, 0x26, 0x1e}};

/* IDiscMaster2, whose methods follow those of IDispatch. */
typedef struct disc_master disc_master;
typedef struct disc_master_table {
	HRESULT (WINAPI *query)(disc_master *, REFIID, void **);
	ULONG (WINAPI *add)(disc_master *);
	ULONG (WINAPI *release)(disc_master *);
	HRESULT (WINAPI *type_count)(disc_master *, UINT *);
	HRESULT (WINAPI *type_info)(disc_master *, UINT, LCID, ITypeInfo **);
	HRESULT (WINAPI *names)(disc_master *, REFIID, LPOLESTR *, UINT, LCID, DISPID *);
	HRESULT (WINAPI *invoke)(disc_master *, DISPID, REFIID, LCID, WORD, DISPPARAMS *, VARIANT *, EXCEPINFO *, UINT *);
	HRESULT (WINAPI *enumerate)(disc_master *, IEnumVARIANT **);
	HRESULT (WINAPI *item)(disc_master *, LONG, BSTR *);
	HRESULT (WINAPI *count)(disc_master *, LONG *);
	HRESULT (WINAPI *supported)(disc_master *, VARIANT_BOOL *);
} disc_master_table;
struct disc_master {
	const disc_master_table *calls;
};

/* The objects hold nothing, so that one of each serves everybody and lives as long as the library. */
static ULONG WINAPI empty_add(IEnumVARIANT *self) { return 2; }
static ULONG WINAPI empty_release(IEnumVARIANT *self) { return 1; }

static HRESULT WINAPI empty_query(IEnumVARIANT *self, REFIID iid, void **out)
{
	if (!out)
		return E_POINTER;
	*out = IsEqualIID(iid, &IID_IUnknown) || IsEqualIID(iid, &IID_IEnumVARIANT) ? self : NULL;
	return *out ? S_OK : E_NOINTERFACE;
}

static HRESULT WINAPI empty_next(IEnumVARIANT *self, ULONG count, VARIANT *out, ULONG *given)
{
	if (given)
		*given = 0;
	return count ? S_FALSE : S_OK;
}

static HRESULT WINAPI empty_skip(IEnumVARIANT *self, ULONG count) { return count ? S_FALSE : S_OK; }
static HRESULT WINAPI empty_reset(IEnumVARIANT *self) { return S_OK; }

static HRESULT WINAPI empty_clone(IEnumVARIANT *self, IEnumVARIANT **out)
{
	if (!out)
		return E_POINTER;
	*out = self;
	return S_OK;
}

static const IEnumVARIANTVtbl empty_table = {empty_query, empty_add, empty_release, empty_next, empty_skip, empty_reset, empty_clone};
static IEnumVARIANT empty = {(IEnumVARIANTVtbl *)&empty_table};

static ULONG WINAPI master_add(disc_master *self) { return 2; }
static ULONG WINAPI master_release(disc_master *self) { return 1; }

static HRESULT WINAPI master_query(disc_master *self, REFIID iid, void **out)
{
	if (!out)
		return E_POINTER;
	*out = IsEqualIID(iid, &IID_IUnknown) || IsEqualIID(iid, &IID_IDispatch) || IsEqualIID(iid, &master_iid) ? self : NULL;
	return *out ? S_OK : E_NOINTERFACE;
}

static HRESULT WINAPI master_enumerate(disc_master *self, IEnumVARIANT **out)
{
	if (!out)
		return E_POINTER;
	*out = &empty;
	return S_OK;
}

static HRESULT WINAPI master_item(disc_master *self, LONG index, BSTR *out)
{
	if (!out)
		return E_POINTER;
	*out = NULL;
	return E_INVALIDARG;
}

static HRESULT WINAPI master_count(disc_master *self, LONG *out)
{
	if (!out)
		return E_POINTER;
	*out = 0;
	return S_OK;
}

/* An environment is supported when it has a drive the program may use. */
static HRESULT WINAPI master_supported(disc_master *self, VARIANT_BOOL *out)
{
	if (!out)
		return E_POINTER;
	*out = VARIANT_FALSE;
	return S_OK;
}

static HRESULT WINAPI master_type_count(disc_master *self, UINT *out)
{
	if (!out)
		return E_POINTER;
	*out = 0;
	return S_OK;
}

static HRESULT WINAPI master_type_info(disc_master *self, UINT index, LCID locale, ITypeInfo **out)
{
	if (out)
		*out = NULL;
	return DISP_E_BADINDEX;
}

enum { MEMBER_ITEM = DISPID_VALUE, MEMBER_COUNT = 1, MEMBER_SUPPORTED = 2 };

static HRESULT WINAPI master_names(disc_master *self, REFIID iid, LPOLESTR *names, UINT count, LCID locale, DISPID *out)
{
	static const struct { const WCHAR *name; DISPID member; } members[] = {{L"Item", MEMBER_ITEM}, {L"Count", MEMBER_COUNT},
		{L"IsSupportedEnvironment", MEMBER_SUPPORTED}, {L"_NewEnum", DISPID_NEWENUM}};
	if (!names || !out || !count)
		return E_INVALIDARG;
	for (UINT at = 0; at < count; ++at)
		out[at] = DISPID_UNKNOWN;
	for (UINT at = 0; at < ARRAYSIZE(members); ++at)
		if (!lstrcmpiW(names[0], members[at].name))
			out[0] = members[at].member;
	return out[0] == DISPID_UNKNOWN || count > 1 ? DISP_E_UNKNOWNNAME : S_OK;
}

static HRESULT WINAPI master_invoke(disc_master *self, DISPID member, REFIID iid, LCID locale, WORD flags, DISPPARAMS *given, VARIANT *out,
	EXCEPINFO *error, UINT *wrong)
{
	if (!out)
		return E_POINTER;
	V_VT(out) = VT_EMPTY;
	switch (member) {
	case MEMBER_ITEM: return E_INVALIDARG;
	case MEMBER_COUNT: V_VT(out) = VT_I4; return master_count(self, &V_I4(out));
	case MEMBER_SUPPORTED: V_VT(out) = VT_BOOL; return master_supported(self, &V_BOOL(out));
	case DISPID_NEWENUM: V_VT(out) = VT_UNKNOWN; V_UNKNOWN(out) = (IUnknown *)&empty; return S_OK;
	default: return DISP_E_MEMBERNOTFOUND;
	}
}

static const disc_master_table master_table = {master_query, master_add, master_release, master_type_count, master_type_info, master_names,
	master_invoke, master_enumerate, master_item, master_count, master_supported};
static disc_master master = {&master_table};

/* ---- the class ---- */

static HRESULT WINAPI maker_query(IClassFactory *self, REFIID iid, void **out)
{
	if (!out)
		return E_POINTER;
	*out = IsEqualIID(iid, &IID_IUnknown) || IsEqualIID(iid, &IID_IClassFactory) ? self : NULL;
	return *out ? S_OK : E_NOINTERFACE;
}

static ULONG WINAPI maker_add(IClassFactory *self) { return 2; }
static ULONG WINAPI maker_release(IClassFactory *self) { return 1; }

static HRESULT WINAPI maker_create(IClassFactory *self, IUnknown *outer, REFIID iid, void **out)
{
	if (out)
		*out = NULL;
	return outer ? CLASS_E_NOAGGREGATION : master_query(&master, iid, out);
}

static HRESULT WINAPI maker_lock(IClassFactory *self, BOOL lock) { return S_OK; }

static const IClassFactoryVtbl maker_table = {maker_query, maker_add, maker_release, maker_create, maker_lock};
static IClassFactory maker = {(IClassFactoryVtbl *)&maker_table};

EXPORT HRESULT WINAPI DllGetClassObject(REFCLSID clsid, REFIID iid, void **out)
{
	if (out)
		*out = NULL;
	return IsEqualCLSID(clsid, &master_class) ? maker_query(&maker, iid, out) : CLASS_E_CLASSNOTAVAILABLE;
}

EXPORT HRESULT WINAPI DllCanUnloadNow(void) { return S_FALSE; }

BOOL WINAPI DllMain(HINSTANCE self, DWORD reason, void *reserved) { return TRUE; }
