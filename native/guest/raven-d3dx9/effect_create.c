/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Making effects, pools and effect compilers, from memory, files and resources. */
#include "effect.h"

/* ---- pools ---- */

static void pool_free(effect_pool *self)
{
	FREE(self);
}
COUNTED(effect_pool, pool, ID3DXEffectPool)

HRESULT WINAPI D3DXCreateEffectPool(ID3DXEffectPool **out)
{
	static ID3DXEffectPoolVtbl methods = {pool_query, pool_add, pool_release};
	if (!out)
		return D3DERR_INVALIDCALL;
	effect_pool *const self = ALLOC(sizeof *self);
	if (!self)
		return E_OUTOFMEMORY;
	self->ID3DXEffectPool_iface.lpVtbl = &methods;
	self->references = 1;
	*out = &self->ID3DXEffectPool_iface;
	return D3D_OK;
}

/* ---- effects ---- */

/* The bytes of an effect: those given, when they are one already, or what the compiler makes of a text. */
static HRESULT effect_bytes(const source_text *from, const D3DXMACRO *defines, ID3DXInclude *include, DWORD flags, ID3DXBuffer **made, ID3DXBuffer **errors,
	const void **data, UINT *size)
{
	*made = NULL;
	*data = from->text;
	*size = (UINT)from->size;
	if (from->size >= 4 && (*(const DWORD *)from->text & 0xffff0000) == 0xfeff0000)
		return D3D_OK;
	const HRESULT result = compile_source(from, defines, include, NULL, "fx_2_0", flags, made, errors);
	if (FAILED(result))
		return result;
	*data = ID3DXBuffer_GetBufferPointer(*made);
	*size = ID3DXBuffer_GetBufferSize(*made);
	return D3D_OK;
}

static HRESULT create_effect(const source_text *from, IDirect3DDevice9 *device, const D3DXMACRO *defines, ID3DXInclude *include, const char *skip, DWORD flags,
	ID3DXEffectPool *pool, ID3DXEffect **out, ID3DXBuffer **errors)
{
	ID3DXBuffer *made;
	const void *data;
	UINT size, count = 0;
	if (errors)
		*errors = NULL;
	if (out)
		*out = NULL;
	if (!device)
		return D3DERR_INVALIDCALL;
	if (!from->size)
		return E_FAIL;
	/* Programs check a text this way: nothing is wrong with asking for no effect. */
	if (!out)
		return D3D_OK;
	/* The constants to leave out are names between semicolons. */
	const size_t length = skip ? strlen(skip) + 1 : 1;
	char *const names = ALLOC(length);
	const char **const list = ALLOC(length * sizeof *list);
	effect *const self = ALLOC(sizeof *self);
	HRESULT result = names && list && self ? effect_bytes(from, defines, include, flags, &made, errors, &data, &size) : E_OUTOFMEMORY;
	if (FAILED(result)) {
		FREE(names);
		FREE(list);
		FREE(self);
		return result;
	}
	if (skip)
		memcpy(names, skip, length);
	for (char *at = names; *at;) {
		at += strspn(at, "; \t\r\n");
		if (!*at)
			break;
		list[count++] = at;
		at += strcspn(at, "; \t\r\n");
		if (*at)
			*at++ = 0;
	}
	result = start_effect(self, device, data, size, flags, (effect_pool *)pool, list, count);
	if (SUCCEEDED(result))
		*out = &self->iface.effect;
	if (made)
		ID3DXBuffer_Release(made);
	FREE(names);
	FREE(list);
	return result;
}
