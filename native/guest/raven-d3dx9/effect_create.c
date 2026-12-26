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

HRESULT WINAPI D3DXCreateEffectEx(IDirect3DDevice9 *device, const void *data, UINT size, const D3DXMACRO *defines, ID3DXInclude *include, const char *skip,
	DWORD flags, ID3DXEffectPool *pool, ID3DXEffect **out, ID3DXBuffer **errors)
{
	const source_text from = {data, size, NULL, NULL, NULL, NULL};
	return data ? create_effect(&from, device, defines, include, skip, flags, pool, out, errors) : D3DERR_INVALIDCALL;
}

HRESULT WINAPI D3DXCreateEffect(IDirect3DDevice9 *device, const void *data, UINT size, const D3DXMACRO *defines, ID3DXInclude *include, DWORD flags,
	ID3DXEffectPool *pool, ID3DXEffect **out, ID3DXBuffer **errors)
{
	return D3DXCreateEffectEx(device, data, size, defines, include, NULL, flags, pool, out, errors);
}

static HRESULT create_from(const WCHAR *path, HMODULE module, const void *resource, BOOL wide, IDirect3DDevice9 *device, const D3DXMACRO *defines,
	ID3DXInclude *include, const char *skip, DWORD flags, ID3DXEffectPool *pool, ID3DXEffect **out, ID3DXBuffer **errors)
{
	source_text from;
	if (!device)
		return D3DERR_INVALIDCALL;
	HRESULT result = open_source(path, module, resource, wide, &from);
	if (FAILED(result))
		return result;
	result = create_effect(&from, device, defines, include, skip, flags, pool, out, errors);
	close_source(&from);
	return result;
}

HRESULT WINAPI D3DXCreateEffectFromFileExW(IDirect3DDevice9 *device, const WCHAR *path, const D3DXMACRO *defines, ID3DXInclude *include, const char *skip,
	DWORD flags, ID3DXEffectPool *pool, ID3DXEffect **out, ID3DXBuffer **errors)
{
	return path ? create_from(path, NULL, NULL, TRUE, device, defines, include, skip, flags, pool, out, errors) : D3DERR_INVALIDCALL;
}

HRESULT WINAPI D3DXCreateEffectFromFileExA(IDirect3DDevice9 *device, const char *path, const D3DXMACRO *defines, ID3DXInclude *include, const char *skip,
	DWORD flags, ID3DXEffectPool *pool, ID3DXEffect **out, ID3DXBuffer **errors)
{
	WCHAR *const wide = path ? wide_text(path) : NULL;
	const HRESULT result = D3DXCreateEffectFromFileExW(device, wide, defines, include, skip, flags, pool, out, errors);
	FREE(wide);
	return result;
}

HRESULT WINAPI D3DXCreateEffectFromFileW(IDirect3DDevice9 *device, const WCHAR *path, const D3DXMACRO *defines, ID3DXInclude *include, DWORD flags,
	ID3DXEffectPool *pool, ID3DXEffect **out, ID3DXBuffer **errors)
{
	return D3DXCreateEffectFromFileExW(device, path, defines, include, NULL, flags, pool, out, errors);
}

HRESULT WINAPI D3DXCreateEffectFromFileA(IDirect3DDevice9 *device, const char *path, const D3DXMACRO *defines, ID3DXInclude *include, DWORD flags,
	ID3DXEffectPool *pool, ID3DXEffect **out, ID3DXBuffer **errors)
{
	return D3DXCreateEffectFromFileExA(device, path, defines, include, NULL, flags, pool, out, errors);
}

HRESULT WINAPI D3DXCreateEffectFromResourceExW(IDirect3DDevice9 *device, HMODULE module, const WCHAR *resource, const D3DXMACRO *defines, ID3DXInclude *include,
	const char *skip, DWORD flags, ID3DXEffectPool *pool, ID3DXEffect **out, ID3DXBuffer **errors)
{
	return create_from(NULL, module, resource, TRUE, device, defines, include, skip, flags, pool, out, errors);
}

HRESULT WINAPI D3DXCreateEffectFromResourceExA(IDirect3DDevice9 *device, HMODULE module, const char *resource, const D3DXMACRO *defines, ID3DXInclude *include,
	const char *skip, DWORD flags, ID3DXEffectPool *pool, ID3DXEffect **out, ID3DXBuffer **errors)
{
	return create_from(NULL, module, resource, FALSE, device, defines, include, skip, flags, pool, out, errors);
}

HRESULT WINAPI D3DXCreateEffectFromResourceW(IDirect3DDevice9 *device, HMODULE module, const WCHAR *resource, const D3DXMACRO *defines, ID3DXInclude *include,
	DWORD flags, ID3DXEffectPool *pool, ID3DXEffect **out, ID3DXBuffer **errors)
{
	return create_from(NULL, module, resource, TRUE, device, defines, include, NULL, flags, pool, out, errors);
}

HRESULT WINAPI D3DXCreateEffectFromResourceA(IDirect3DDevice9 *device, HMODULE module, const char *resource, const D3DXMACRO *defines, ID3DXInclude *include,
	DWORD flags, ID3DXEffectPool *pool, ID3DXEffect **out, ID3DXBuffer **errors)
{
	return create_from(NULL, module, resource, FALSE, device, defines, include, NULL, flags, pool, out, errors);
}

HRESULT WINAPI D3DXDisassembleEffect(ID3DXEffect *iface, BOOL colored, ID3DXBuffer **out)
{
	const effect *const self = (effect *)iface;
	(void)colored;
	return self && out ? disassemble(self->file, self->file_size, out) : D3DERR_INVALIDCALL;
}

/* ---- effect compilers ---- */

#define SELF(iface) ((effect *)(iface))

static HRESULT WINAPI compiler_set_literal(ID3DXEffectCompiler *iface, D3DXHANDLE handle, BOOL literal)
{
	parameter *const own = find_parameter(SELF(iface), handle);
	if (!own)
		return D3DERR_INVALIDCALL;
	own->flags = literal ? own->flags | D3DX_PARAMETER_LITERAL : own->flags & ~D3DX_PARAMETER_LITERAL;
	return D3D_OK;
}

static HRESULT WINAPI compiler_get_literal(ID3DXEffectCompiler *iface, D3DXHANDLE handle, BOOL *literal)
{
	const parameter *const own = find_parameter(SELF(iface), handle);
	if (!own || !literal)
		return D3DERR_INVALIDCALL;
	*literal = (own->flags & D3DX_PARAMETER_LITERAL) != 0;
	return D3D_OK;
}

static source_text own_text(const effect *self)
{
	const source_text text = {ID3DXBuffer_GetBufferPointer(self->text), ID3DXBuffer_GetBufferSize(self->text), NULL, NULL, NULL, NULL};
	return text;
}

static HRESULT WINAPI compiler_compile(ID3DXEffectCompiler *iface, DWORD flags, ID3DXBuffer **out, ID3DXBuffer **errors)
{
	const source_text text = own_text(SELF(iface));
	if (errors)
		*errors = NULL;
	return out ? compile_source(&text, NULL, NULL, NULL, "fx_2_0", flags, out, errors) : D3DERR_INVALIDCALL;
}

static HRESULT WINAPI compiler_compile_shader(ID3DXEffectCompiler *iface, D3DXHANDLE function, const char *target, DWORD flags, ID3DXBuffer **out,
	ID3DXBuffer **errors, ID3DXConstantTable **table)
{
	const source_text text = own_text(SELF(iface));
	if (!function || !target || !out)
		return D3DERR_INVALIDCALL;
	return D3DXCompileShader(text.text, (UINT)text.size, NULL, NULL, function, target, flags, out, errors, table);
}

static HRESULT create_compiler(const source_text *from, const D3DXMACRO *defines, ID3DXInclude *include, DWORD flags, ID3DXEffectCompiler **out,
	ID3DXBuffer **errors)
{
	static ID3DXEffectCompilerVtbl methods = {.SetLiteral = compiler_set_literal, .GetLiteral = compiler_get_literal, .CompileEffect = compiler_compile,
		.CompileShader = compiler_compile_shader};
	ID3DXBuffer *text = NULL, *made = NULL;
	const void *data;
	UINT size;
	if (errors)
		*errors = NULL;
	if (!out)
		return D3DERR_INVALIDCALL;
	*out = NULL;
	effect *const self = ALLOC(sizeof *self);
	if (!self)
		return E_OUTOFMEMORY;
	HRESULT result = preprocess_source(from, defines, include, &text, errors);
	if (SUCCEEDED(result)) {
		const source_text whole = {ID3DXBuffer_GetBufferPointer(text), ID3DXBuffer_GetBufferSize(text), NULL, NULL, NULL, NULL};
		result = effect_bytes(&whole, NULL, NULL, flags, &made, errors, &data, &size);
	}
	if (FAILED(result)) {
		if (text)
			ID3DXBuffer_Release(text);
		FREE(self);
		return result;
	}
	self->text = text;
	result = start_effect(self, NULL, data, size, flags, NULL, NULL, 0);
	if (made)
		ID3DXBuffer_Release(made);
	if (FAILED(result))
		return result;
	memcpy(&methods, &base_methods, sizeof base_methods);
	self->iface.compiler.lpVtbl = &methods;
	*out = &self->iface.compiler;
	return D3D_OK;
}

FROM_TEXTS(D3DXCreateEffectCompiler, create_compiler, (const D3DXMACRO *defines, ID3DXInclude *include, DWORD flags, ID3DXEffectCompiler **out,
	ID3DXBuffer **errors), (defines, include, flags, out, errors))
