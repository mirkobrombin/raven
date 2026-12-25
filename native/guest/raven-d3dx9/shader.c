/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Shaders from text, which d3dcompiler_47.dll makes, and what their code says of itself. */
#include "shader.h"

/* The compiler's blobs are laid out as the library's buffers are, down to the name of the interface. */

typedef HRESULT (WINAPI *compile_text)(const void *, SIZE_T, const char *, const D3DXMACRO *, ID3DXInclude *, const char *, const char *, UINT, UINT,
	ID3DXBuffer **, ID3DXBuffer **);
typedef HRESULT (WINAPI *assemble_text)(const void *, SIZE_T, const char *, const D3DXMACRO *, ID3DXInclude *, UINT, ID3DXBuffer **, ID3DXBuffer **);
typedef HRESULT (WINAPI *preprocess_text)(const void *, SIZE_T, const char *, const D3DXMACRO *, ID3DXInclude *, ID3DXBuffer **, ID3DXBuffer **);
typedef HRESULT (WINAPI *disassemble_code)(const void *, SIZE_T, UINT, const char *, ID3DXBuffer **);

static FARPROC compiler_call(const char *name)
{
	static HMODULE compiler;
	if (!compiler) {
		const HMODULE loaded = LoadLibraryW(L"d3dcompiler_47.dll");
		if (loaded && InterlockedCompareExchangePointer((void **)&compiler, loaded, NULL))
			FreeLibrary(loaded);
	}
	return compiler ? GetProcAddress(compiler, name) : NULL;
}

/* Errors of a compile say so in the library's own code. */
static HRESULT compiled(HRESULT result)
{
	return result == E_FAIL ? D3DXERR_INVALIDDATA : result;
}

HRESULT compile_source(const source_text *from, const D3DXMACRO *defines, ID3DXInclude *include, const char *entry, const char *target, DWORD flags,
	ID3DXBuffer **code, ID3DXBuffer **errors)
{
	const compile_text call = (compile_text)(void *)compiler_call("D3DCompile");
	/* Shaders of the first model are made for the second, which every device that runs them takes. */
	if (target && !strncmp(target, "vs_1_", 5))
		target = "vs_2_0";
	else if (target && !strncmp(target, "ps_1_", 5))
		target = "ps_2_0";
	/* The compiler writes its warnings about effects also where nobody asked for them. */
	ID3DXBuffer *said = NULL;
	const HRESULT result = call ? compiled(call(from->text, from->size, from->name, defines, include ? include : from->include, entry, target, flags & 0xffff, 0,
		code, &said)) : E_NOTIMPL;
	if (errors)
		*errors = said;
	else if (said)
		ID3DXBuffer_Release(said);
	return result;
}

/* A text in memory, a file or a resource. The includes of a file are looked for beside it, which the compiler does by itself when asked to. */
#define FILE_INCLUDES ((ID3DXInclude *)1)

HRESULT open_source(const WCHAR *path, HMODULE module, const void *resource, BOOL wide, source_text *out)
{
	DWORD size;
	memset(out, 0, sizeof *out);
	if (path) {
		void *data;
		const HRESULT result = read_file(path, &data, &size);
		if (FAILED(result))
			return result;
		const int length = WideCharToMultiByte(CP_ACP, 0, path, -1, NULL, 0, NULL, NULL);
		out->own_name = ALLOC(length);
		if (out->own_name)
			WideCharToMultiByte(CP_ACP, 0, path, -1, out->own_name, length, NULL, NULL);
		out->name = out->own_name;
		out->text = out->own_text = data;
		out->include = FILE_INCLUDES;
	} else {
		const void *data;
		const HRESULT result = find_resource(module, resource, wide, NULL, &data, &size);
		if (FAILED(result))
			return result;
		out->text = data;
	}
	out->size = size;
	return D3D_OK;
}

void close_source(source_text *source)
{
	FREE(source->own_text);
	FREE(source->own_name);
	memset(source, 0, sizeof *source);
}
