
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
