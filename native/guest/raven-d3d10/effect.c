/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Effects and the pools they share variables in. */
#include "effect.h"

/* What lives as long as an effect does. */
void *keep(effect *self, size_t size)
{
	block *const own = size <= (size_t)-1 - sizeof *own ? ALLOC(sizeof *own + size) : NULL;
	if (!own)
		return NULL;
	own->next = self->blocks;
	self->blocks = own;
	return own->data;
}

BOOL same_word(const char *a, const char *b)
{
	return !lstrcmpiA(a, b);
}

variable *effect_variable(effect *of, const char *name, BOOL buffer, UINT *element)
{
	size_t length = strlen(name);
	*element = 0;
	/* An array may be named whole, or by the element that is read. */
	if (length > 3 && name[length - 1] == ']') {
		size_t at = length - 1;
		while (at && name[at] != '[')
			--at;
		for (size_t digit = at + 1; name[digit] >= '0' && name[digit] <= '9'; ++digit)
			*element = *element * 10 + (UINT)(name[digit] - '0');
		length = at;
	}
	variable **const list = buffer ? of->buffers : of->variables;
	const UINT count = buffer ? of->buffer_count : of->variable_count;
	for (UINT index = 0; index < count; ++index) {
		const char *const own = list[index]->name;
		if (own && strlen(own) == length && !memcmp(own, name, length))
			return list[index];
	}
	return of->pool ? effect_variable(of->pool, name, buffer, element) : NULL;
}

/* ---- effects ---- */

static HRESULT WINAPI effect_query(ID3D10Effect *iface, REFIID iid, void **out)
{
	if (!out)
		return E_INVALIDARG;
	*out = IsEqualIID(iid, &IID_IUnknown) || IsEqualIID(iid, &IID_ID3D10Effect) ? iface : NULL;
	if (!*out)
		return E_NOINTERFACE;
	CALL(iface, AddRef);
	return S_OK;
}

static ULONG WINAPI effect_add(ID3D10Effect *iface)
{
	return InterlockedIncrement(&((effect *)iface)->references);
}

static void drop(void *place)
{
	IUnknown *const object = *(IUnknown **)place;
	if (object)
		CALL(object, Release);
}
