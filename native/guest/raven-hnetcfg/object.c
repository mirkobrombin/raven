
HRESULT WINAPI thing_Invoke(void *face, DISPID id, REFIID riid, LCID locale, WORD flags, DISPPARAMS *params, VARIANT *out, EXCEPINFO *info, UINT *wrong)
{
	const member *const one = find_member(((thing *)face)->kind, id, flags & DISPATCH_PROPERTYPUTREF ? flags | DISPATCH_PROPERTYPUT : flags);
	VARIANT given[8], kept[8], answer, *places[8];
	VARTYPE types[8];
	HRESULT status = S_OK, called;
	UINT count, index;
	if (!one)
		return DISP_E_MEMBERNOTFOUND;
	count = (UINT)lstrlenA(one->takes);
	if (params->cArgs != count)
		return DISP_E_BADPARAMCOUNT;
	for (index = 0; index < 8; ++index) {
		VariantInit(&given[index]);
		VariantInit(&kept[index]);
	}
	for (index = 0; SUCCEEDED(status) && index < count; ++index) {
		VARIANT *const argument = &params->rgvarg[count - 1 - index];
		const char kind = one->takes[index];
		if (kind == 'p') {
			types[index] = VT_BYREF | VT_VARIANT;
			given[index].vt = VT_BYREF | VT_VARIANT;
			given[index].pvarVal = argument->vt == (VT_BYREF | VT_VARIANT) ? argument->pvarVal : &kept[index];
		} else if (kind == 'v') {
			status = VariantCopyInd(&kept[index], argument);
			types[index] = VT_VARIANT;
			given[index] = kept[index];
		} else {
			types[index] = kind == 's' ? VT_BSTR : kind == 'b' ? VT_BOOL : kind == 'c' ? VT_UI1 : kind == 'u' ? VT_DISPATCH : VT_I4;
			status = VariantChangeType(&kept[index], argument, 0, types[index]);
			given[index] = kept[index];
		}
		places[index] = &given[index];
	}
	if (FAILED(status)) {
		if (wrong)
			*wrong = count - index;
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
		status = DispCallFunc(face, one->place * sizeof(void *), CC_STDCALL, VT_ERROR, count + (one->gives != 0), types, places, &result);
		called = SUCCEEDED(status) ? result.scode : status;
		if (SUCCEEDED(called) && one->gives && one->gives != 'v')
			answer.vt = one->gives == 's' ? VT_BSTR : one->gives == 'b' ? VT_BOOL : one->gives == 'u' ? VT_DISPATCH : VT_I4;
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
	IDispatch **items;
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
			IDispatch_Release(self->items[index]);
		release_memory(self->items);
		release_memory(self);
		InterlockedDecrement(&objects);
	}
	return left;
}

static HRESULT WINAPI walk_Next(IEnumVARIANT *face, ULONG count, VARIANT *out, ULONG *got)
{
	walk *const self = (walk *)face;
	ULONG done = 0;
	while (done < count && self->at < self->count) {
		out[done].vt = VT_DISPATCH;
		out[done].pdispVal = self->items[self->at++];
		IDispatch_AddRef(out[done].pdispVal);
		++done;
	}
	if (got)
		*got = done;
	return done == count ? S_OK : S_FALSE;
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
	IDispatch **const items = allocate((self->count + 1) * sizeof *items);
	HRESULT status;
	int index;
	*out = NULL;
	if (!items)
		return E_OUTOFMEMORY;
	for (index = 0; index < self->count; ++index) {
		items[index] = self->items[index];
		IDispatch_AddRef(items[index]);
	}
	status = list_objects(items, self->count, (IUnknown **)out);
	if (SUCCEEDED(status))
		((walk *)*out)->at = self->at;
	return status;
}

static IEnumVARIANTVtbl walk_methods = {walk_QueryInterface, walk_AddRef, walk_Release, walk_Next, walk_Skip, walk_Reset, walk_Clone};

HRESULT list_objects(IDispatch **items, int count, IUnknown **out)
{
	walk *const made = allocate(sizeof *made);
	*out = NULL;
	if (!made) {
		while (count--)
			IDispatch_Release(items[count]);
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
