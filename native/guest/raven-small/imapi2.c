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
