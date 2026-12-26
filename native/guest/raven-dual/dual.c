/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* What the libraries of dual interfaces share: IUnknown and IDispatch over the tables of members, lists, and the objects of classes. */
#include "dual.h"
#include "type_name.h"

LONG objects;

void *allocate(SIZE_T size) { return HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, size); }

void release_memory(void *memory)
{
	if (memory)
		HeapFree(GetProcessHeap(), 0, memory);
}

HRESULT give_text(BSTR *out, const WCHAR *text)
{
	if (!out)
		return E_POINTER;
	*out = text ? SysAllocString(text) : NULL;
	return text && !*out ? E_OUTOFMEMORY : S_OK;
}

HRESULT WINAPI thing_QueryInterface(void *face, REFIID riid, void **out)
{
	thing *const self = face;
	int index;
	BOOL known = IsEqualGUID(riid, &IID_IUnknown) || IsEqualGUID(riid, &IID_IDispatch);
	if (!out)
		return E_POINTER;
	for (index = 0; index < (int)ARRAYSIZE(self->kind->faces) && self->kind->faces[index]; ++index)
		known |= IsEqualGUID(riid, self->kind->faces[index]);
	*out = known ? self : NULL;
	if (!known)
		return self->kind->more ? self->kind->more(self, riid, out) : E_NOINTERFACE;
	thing_AddRef(self);
	return S_OK;
}

ULONG WINAPI thing_AddRef(void *face) { return InterlockedIncrement(&((thing *)face)->references); }

ULONG WINAPI thing_Release(void *face)
{
	thing *const self = face;
	const ULONG left = InterlockedDecrement(&self->references);
	if (!left) {
		if (self->kind->end)
			self->kind->end(self);
		release_memory(self);
		InterlockedDecrement(&objects);
	}
	return left;
}

HRESULT WINAPI thing_GetTypeInfoCount(void *face, UINT *count) { return *count = 0, S_OK; }
HRESULT WINAPI thing_GetTypeInfo(void *face, UINT index, LCID locale, ITypeInfo **out) { return type_name_new(((thing *)face)->kind->type, index, out); }

/* The member meant when a script names none. */
static const WCHAR *default_name(const thing_kind *kind) { return kind->value ? kind->value : L"Item"; }

/* A name's number is its own or one more than its first place in the table; those of a list's walk and of the member meant without a name are fixed. */
static DISPID number_of(const thing_kind *kind, int at)
{
	const member *const one = &kind->members[at];
	return one->id ? one->id : !lstrcmpW(one->name, L"_NewEnum") ? DISPID_NEWENUM : !lstrcmpW(one->name, default_name(kind)) ? DISPID_VALUE : at + 1;
}

HRESULT WINAPI thing_GetIDsOfNames(void *face, REFIID riid, LPOLESTR *names, UINT count, LCID locale, DISPID *ids)
{
	const thing_kind *const kind = ((thing *)face)->kind;
	UINT index;
	int at;
	for (index = 0; index < count; ++index)
		ids[index] = DISPID_UNKNOWN;
	for (at = 0; count && at < kind->count; ++at)
		if (!lstrcmpiW(names[0], kind->members[at].name)) {
			ids[0] = number_of(kind, at);
			return count == 1 ? S_OK : DISP_E_UNKNOWNNAME;
		}
	return DISP_E_UNKNOWNNAME;
}

static const member *find_member(const thing_kind *kind, DISPID id, WORD flags)
{
	const WCHAR *name = id == DISPID_VALUE ? default_name(kind) : L"";
	int at;
	for (at = 0; at < kind->count; ++at)
		if (number_of(kind, at) == id) {
			name = kind->members[at].name;
			break;
		}
	for (at = 0; at < kind->count; ++at)
		if (kind->members[at].kind & flags && !lstrcmpW(kind->members[at].name, name))
			return &kind->members[at];
	/* Scripts say a method and a property with arguments alike. */
	for (at = 0; !(flags & (DISPATCH_PROPERTYPUT | DISPATCH_PROPERTYPUTREF)) && at < kind->count; ++at)
		if (kind->members[at].kind != DISPATCH_PROPERTYPUT && !lstrcmpW(kind->members[at].name, name))
			return &kind->members[at];
	return NULL;
}

/* As many as any member takes, with a place for what it gives. */
enum { ARGUMENTS = 14 };

HRESULT WINAPI thing_Invoke(void *face, DISPID id, REFIID riid, LCID locale, WORD flags, DISPPARAMS *params, VARIANT *out, EXCEPINFO *info, UINT *wrong)
{
	const member *const one = find_member(((thing *)face)->kind, id, flags & DISPATCH_PROPERTYPUTREF ? flags | DISPATCH_PROPERTYPUT : flags);
	VARIANT given[ARGUMENTS], kept[ARGUMENTS], answer, *places[ARGUMENTS];
	VARTYPE types[ARGUMENTS];
	IErrorInfo *said = NULL;
	HRESULT status = S_OK, called;
	UINT count, index;
	if (!one)
		return DISP_E_MEMBERNOTFOUND;
	count = (UINT)lstrlenA(one->takes);
	if (params->cArgs > count || params->cArgs + (UINT)one->optional < count)
		return DISP_E_BADPARAMCOUNT;
	for (index = 0; index < ARGUMENTS; ++index) {
		VariantInit(&given[index]);
		VariantInit(&kept[index]);
	}
	for (index = 0; SUCCEEDED(status) && index < count; ++index) {
		VARIANT missing = {{{VT_ERROR}}};
		VARIANT *const argument = index < params->cArgs ? &params->rgvarg[params->cArgs - 1 - index] : &missing;
		const char kind = one->takes[index];
		if (argument == &missing)
			missing.scode = DISP_E_PARAMNOTFOUND;
		if (kind == 'p') {
			types[index] = VT_BYREF | VT_VARIANT;
			given[index].vt = VT_BYREF | VT_VARIANT;
			if (argument->vt == (VT_BYREF | VT_VARIANT)) {
				given[index].pvarVal = argument->pvarVal;
			} else {
				status = VariantCopyInd(&kept[index], argument);
				given[index].pvarVal = &kept[index];
			}
		} else if (kind == 'v') {
			status = VariantCopyInd(&kept[index], argument);
			types[index] = VT_VARIANT;
			given[index] = kept[index];
		} else {
			const BOOL left = argument->vt == VT_ERROR && argument->scode == DISP_E_PARAMNOTFOUND;
			types[index] = kind == 's' ? VT_BSTR : kind == 'b' || kind == 'o' ? VT_BOOL : kind == 'c' ? VT_UI1 : kind == 'd' ? VT_DATE : kind == 'u' ? VT_DISPATCH : VT_I4;
			if (left || (types[index] == VT_DISPATCH && (argument->vt == VT_EMPTY || argument->vt == VT_NULL)) || (types[index] == VT_BSTR && argument->vt == VT_NULL)) {
				kept[index].vt = types[index];
				kept[index].lVal = kind == 'm' || kind == 'o' ? -1 : 0;
				if (types[index] == VT_BSTR || types[index] == VT_DISPATCH)
					kept[index].byref = NULL;
			} else {
				status = VariantChangeType(&kept[index], argument, 0, types[index]);
			}
			given[index] = kept[index];
		}
		places[index] = &given[index];
	}
	if (FAILED(status)) {
		if (wrong)
			*wrong = params->cArgs - index;
	} else {
		VARIANT place, result;
		VariantInit(&answer);
		VariantInit(&result);
		if (one->gives) {
			place.vt = VT_BYREF;
			place.byref = one->gives == 'v' ? (void *)&answer : (void *)&answer.byref;
			types[count] = VT_BYREF | VT_VARIANT;
			places[count] = &place;
		}
		SetErrorInfo(0, NULL);
		status = DispCallFunc(face, one->place * sizeof(void *), CC_STDCALL, VT_ERROR, count + (one->gives != 0), types, places, &result);
		called = SUCCEEDED(status) ? result.scode : status;
		if (SUCCEEDED(called) && one->gives && one->gives != 'v')
			answer.vt = one->gives == 's' ? VT_BSTR : one->gives == 'b' ? VT_BOOL : one->gives == 'u' ? VT_DISPATCH : one->gives == 'd' ? VT_DATE : VT_I4;
		if (SUCCEEDED(called) && id == DISPID_NEWENUM)
			answer.vt = VT_UNKNOWN;
		if (out && SUCCEEDED(called))
			*out = answer;
		else
			VariantClear(&answer);
		status = called;
		if (FAILED(status) && info) {
			ZeroMemory(info, sizeof *info);
			info->scode = status;
			if (GetErrorInfo(0, &said) == S_OK) {
				IErrorInfo_GetSource(said, &info->bstrSource);
				IErrorInfo_GetDescription(said, &info->bstrDescription);
				IErrorInfo_Release(said);
			}
			status = DISP_E_EXCEPTION;
		}
	}
	for (index = 0; index < count; ++index)
		VariantClear(&kept[index]);
	return status;
}

void *thing_new(SIZE_T size, const void *methods, const thing_kind *kind)
{
	thing *const made = allocate(size);
	if (!made)
		return NULL;
	made->methods = methods;
	made->references = 1;
	made->kind = kind;
	InterlockedIncrement(&objects);
	return made;
}

/* ---- lists ---- */

typedef struct {
	IEnumVARIANT face;
	LONG references;
	VARIANT *items;
	int count, at;
} walk;

static HRESULT WINAPI walk_QueryInterface(IEnumVARIANT *face, REFIID riid, void **out)
{
	*out = IsEqualGUID(riid, &IID_IUnknown) || IsEqualGUID(riid, &IID_IEnumVARIANT) ? face : NULL;
	if (!*out)
		return E_NOINTERFACE;
	IEnumVARIANT_AddRef(face);
	return S_OK;
}

static ULONG WINAPI walk_AddRef(IEnumVARIANT *face) { return InterlockedIncrement(&((walk *)face)->references); }

static ULONG WINAPI walk_Release(IEnumVARIANT *face)
{
	walk *const self = (walk *)face;
	const ULONG left = InterlockedDecrement(&self->references);
	int index;
	if (!left) {
		for (index = 0; index < self->count; ++index)
			VariantClear(&self->items[index]);
		release_memory(self->items);
		release_memory(self);
		InterlockedDecrement(&objects);
	}
	return left;
}

static HRESULT WINAPI walk_Next(IEnumVARIANT *face, ULONG count, VARIANT *out, ULONG *got)
{
	walk *const self = (walk *)face;
	HRESULT status = S_OK;
	ULONG done = 0;
	while (SUCCEEDED(status) && done < count && self->at < self->count) {
		VariantInit(&out[done]);
		status = VariantCopy(&out[done], &self->items[self->at]);
		if (SUCCEEDED(status)) {
			++self->at;
			++done;
		}
	}
	if (got)
		*got = done;
	return FAILED(status) ? status : done == count ? S_OK : S_FALSE;
}

static HRESULT WINAPI walk_Skip(IEnumVARIANT *face, ULONG count)
{
	walk *const self = (walk *)face;
	const BOOL whole = count <= (ULONG)(self->count - self->at);
	self->at = whole ? self->at + (int)count : self->count;
	return whole ? S_OK : S_FALSE;
}

static HRESULT WINAPI walk_Reset(IEnumVARIANT *face) { return ((walk *)face)->at = 0, S_OK; }

static HRESULT WINAPI walk_Clone(IEnumVARIANT *face, IEnumVARIANT **out)
{
	const walk *const self = (walk *)face;
	VARIANT *const items = allocate((self->count + 1) * sizeof *items);
	HRESULT status = S_OK;
	int index;
	*out = NULL;
	if (!items)
		return E_OUTOFMEMORY;
	for (index = 0; SUCCEEDED(status) && index < self->count; ++index)
		status = VariantCopy(&items[index], &self->items[index]);
	if (FAILED(status)) {
		while (index--)
			VariantClear(&items[index]);
		release_memory(items);
		return status;
	}
	status = list_values(items, self->count, (IUnknown **)out);
	if (SUCCEEDED(status))
		((walk *)*out)->at = self->at;
	return status;
}

static IEnumVARIANTVtbl walk_methods = {walk_QueryInterface, walk_AddRef, walk_Release, walk_Next, walk_Skip, walk_Reset, walk_Clone};

HRESULT list_values(VARIANT *items, int count, IUnknown **out)
{
	walk *const made = allocate(sizeof *made);
	*out = NULL;
	if (!made) {
		while (count--)
			VariantClear(&items[count]);
		release_memory(items);
		return E_OUTOFMEMORY;
	}
	made->face.lpVtbl = &walk_methods;
	made->references = 1;
	made->items = items;
	made->count = count;
	InterlockedIncrement(&objects);
	*out = (IUnknown *)&made->face;
	return S_OK;
}

HRESULT list_objects(IDispatch **items, int count, IUnknown **out)
{
	VARIANT *const values = allocate((count + 1) * sizeof *values);
	int index;
	*out = NULL;
	for (index = 0; index < count; ++index) {
		if (!values) {
			IDispatch_Release(items[index]);
			continue;
		}
		values[index].vt = VT_DISPATCH;
		values[index].pdispVal = items[index];
	}
	release_memory(items);
	return values ? list_values(values, count, out) : E_OUTOFMEMORY;
}

/* ---- the objects of classes ---- */

typedef struct {
	IClassFactory face;
	LONG references;
	HRESULT (*create)(IDispatch **out);
} factory;

static HRESULT WINAPI factory_QueryInterface(IClassFactory *face, REFIID riid, void **out)
{
	*out = IsEqualGUID(riid, &IID_IUnknown) || IsEqualGUID(riid, &IID_IClassFactory) ? face : NULL;
	if (!*out)
		return E_NOINTERFACE;
	IClassFactory_AddRef(face);
	return S_OK;
}

static ULONG WINAPI factory_AddRef(IClassFactory *face) { return InterlockedIncrement(&((factory *)face)->references); }

static ULONG WINAPI factory_Release(IClassFactory *face)
{
	const ULONG left = InterlockedDecrement(&((factory *)face)->references);
	if (!left) {
		release_memory(face);
		InterlockedDecrement(&objects);
	}
	return left;
}

static HRESULT WINAPI factory_CreateInstance(IClassFactory *face, IUnknown *outer, REFIID riid, void **out)
{
	IDispatch *made;
	HRESULT status;
	*out = NULL;
	if (outer)
		return CLASS_E_NOAGGREGATION;
	if (FAILED(status = ((factory *)face)->create(&made)))
		return status;
	status = IDispatch_QueryInterface(made, riid, out);
	IDispatch_Release(made);
	return status;
}

static HRESULT WINAPI factory_LockServer(IClassFactory *face, BOOL lock)
{
	if (lock)
		InterlockedIncrement(&objects);
	else
		InterlockedDecrement(&objects);
	return S_OK;
}

static IClassFactoryVtbl factory_methods = {factory_QueryInterface, factory_AddRef, factory_Release, factory_CreateInstance, factory_LockServer};

HRESULT class_object(HRESULT (*create)(IDispatch **out), REFIID riid, void **out)
{
	factory *const made = allocate(sizeof *made);
	HRESULT status;
	if (!made)
		return E_OUTOFMEMORY;
	made->face.lpVtbl = &factory_methods;
	made->references = 1;
	made->create = create;
	InterlockedIncrement(&objects);
	status = IClassFactory_QueryInterface(&made->face, riid, out);
	IClassFactory_Release(&made->face);
	return status;
}
