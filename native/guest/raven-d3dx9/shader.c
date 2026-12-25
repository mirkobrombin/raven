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

static HRESULT compile_shader(const source_text *from, const D3DXMACRO *defines, ID3DXInclude *include, const char *entry, const char *target, DWORD flags,
	ID3DXBuffer **shader, ID3DXBuffer **errors, ID3DXConstantTable **table)
{
	ID3DXBuffer *code = NULL;
	if (shader)
		*shader = NULL;
	if (table)
		*table = NULL;
	HRESULT result = compile_source(from, defines, include, entry, target, flags, &code, errors);
	if (SUCCEEDED(result) && table)
		result = D3DXGetShaderConstantTable(ID3DXBuffer_GetBufferPointer(code), table);
	if (SUCCEEDED(result) && shader) {
		*shader = code;
		code = NULL;
	}
	if (code)
		ID3DXBuffer_Release(code);
	return result;
}

static HRESULT assemble_shader(const source_text *from, const D3DXMACRO *defines, ID3DXInclude *include, DWORD flags, ID3DXBuffer **shader,
	ID3DXBuffer **errors)
{
	const assemble_text call = (assemble_text)(void *)compiler_call("D3DAssemble");
	ID3DXBuffer *code = NULL;
	if (shader)
		*shader = NULL;
	const HRESULT result = call ? call(from->text, from->size, from->name, defines, include ? include : from->include, flags, &code, errors) : E_NOTIMPL;
	if (shader)
		*shader = code;
	else if (code)
		ID3DXBuffer_Release(code);
	return result;
}

HRESULT preprocess_source(const source_text *from, const D3DXMACRO *defines, ID3DXInclude *include, ID3DXBuffer **text, ID3DXBuffer **errors)
{
	const preprocess_text call = (preprocess_text)(void *)compiler_call("D3DPreprocess");
	return call ? compiled(call(from->text, from->size, from->name, defines, include ? include : from->include, text, errors)) : E_NOTIMPL;
}

FROM_TEXTS(D3DXCompileShader, compile_shader, (const D3DXMACRO *defines, ID3DXInclude *include, const char *entry, const char *target, DWORD flags,
	ID3DXBuffer **shader, ID3DXBuffer **errors, ID3DXConstantTable **table), (defines, include, entry, target, flags, shader, errors, table))
FROM_TEXTS(D3DXAssembleShader, assemble_shader, (const D3DXMACRO *defines, ID3DXInclude *include, DWORD flags, ID3DXBuffer **shader, ID3DXBuffer **errors),
	(defines, include, flags, shader, errors))
FROM_TEXTS(D3DXPreprocessShader, preprocess_source, (const D3DXMACRO *defines, ID3DXInclude *include, ID3DXBuffer **text, ID3DXBuffer **errors),
	(defines, include, text, errors))

HRESULT WINAPI D3DXDisassembleShader(const DWORD *code, BOOL colored, const char *comments, ID3DXBuffer **out)
{
	const disassemble_code call = (disassemble_code)(void *)compiler_call("D3DDisassemble");
	(void)colored;
	if (!code || !out)
		return D3DERR_INVALIDCALL;
	return call ? call(code, D3DXGetShaderSize(code), 0, comments, out) : E_NOTIMPL;
}

HRESULT disassemble(const void *code, UINT size, ID3DXBuffer **out)
{
	const disassemble_code call = (disassemble_code)(void *)compiler_call("D3DDisassemble");
	return call ? call(code, size, 0, NULL, out) : E_NOTIMPL;
}

/* ---- the code ---- */

enum { OPCODE_COMMENT = 0xfffe, OPCODE_END = 0xffff, OPCODE_DEFINE = 81, OPCODE_DECLARE = 31 };

/* The place after the instruction or comment at `at`. Shader model 1 does not say how long an instruction is, but its parameters have the top bit set. */
static const DWORD *after(const DWORD *at, UINT major)
{
	const DWORD token = *at++;
	if ((token & 0xffff) == OPCODE_COMMENT)
		return at + (token >> 16 & 0x7fff);
	if (major >= 2)
		return at + (token >> 24 & 15);
	if ((token & 0xffff) == OPCODE_DEFINE)
		return at + 5;
	while (*at & 0x80000000)
		++at;
	return at;
}

static BOOL is_code(const DWORD *code)
{
	const DWORD kind = code ? *code >> 16 : 0;
	return kind == 0xffff || kind == 0xfffe || kind == 0x4658 || kind == 0x5458;
}

UINT WINAPI D3DXGetShaderSize(const DWORD *code)
{
	if (!code)
		return 0;
	const UINT major = *code >> 8 & 0xff;
	const DWORD *at = code + 1;
	while (*at != OPCODE_END)
		at = after(at, major);
	return (UINT)(at + 1 - code) * sizeof *code;
}

DWORD WINAPI D3DXGetShaderVersion(const DWORD *code)
{
	return code ? *code : 0;
}

HRESULT WINAPI D3DXFindShaderComment(const DWORD *code, DWORD tag, const void **data, UINT *size)
{
	if (data)
		*data = NULL;
	if (size)
		*size = 0;
	if (!code)
		return D3DERR_INVALIDCALL;
	if (!is_code(code))
		return D3DXERR_INVALIDDATA;
	const UINT major = *code >> 8 & 0xff;
	for (const DWORD *at = code + 1; *at != OPCODE_END; at = after(at, major)) {
		const UINT words = *at >> 16 & 0x7fff;
		if ((*at & 0xffff) != OPCODE_COMMENT || !words || at[1] != tag)
			continue;
		if (data)
			*data = at + 2;
		if (size)
			*size = (words - 1) * sizeof *at;
		return D3D_OK;
	}
	return S_FALSE;
}

/* What the registers of a program are declared for; before shader model 3 some kinds of register say it by themselves. */
static HRESULT list_semantics(const DWORD *code, BOOL output, D3DXSEMANTIC *out, UINT *count)
{
	enum { KIND_INPUT = 1, KIND_TEXTURE = 3, KIND_POSITION = 4, KIND_COLOR = 5, KIND_OUTPUT = 6 };
	static const BYTE fixed[3] = {D3DDECLUSAGE_POSITION, D3DDECLUSAGE_FOG, D3DDECLUSAGE_PSIZE};
	D3DXSEMANTIC found[MAXD3DDECLLENGTH];
	UINT used = 0;
	if (!code)
		return D3DERR_INVALIDCALL;
	const UINT major = *code >> 8 & 0xff;
	const BOOL pixel = *code >> 16 == 0xffff;
	for (const DWORD *at = code + 1; *at != OPCODE_END; at = after(at, major)) {
		const DWORD opcode = *at & 0xffff;
		D3DXSEMANTIC own;
		if (opcode == OPCODE_COMMENT || opcode == OPCODE_DEFINE)
			continue;
		const BOOL declared = opcode == OPCODE_DECLARE;
		const DWORD *const to = declared ? at + 2 : at + 1;
		if (!(*to & 0x80000000))
			continue;
		const UINT kind = (*to >> 28 & 7) | (*to >> 8 & 0x18), number = *to & 0x7ff;
		if (declared && kind == (output ? KIND_OUTPUT : KIND_INPUT) && !(pixel && major < 3)) {
			own.Usage = at[1] & 31;
			own.UsageIndex = at[1] >> 16 & 15;
		} else if (declared && !output && pixel && major < 3 && (kind == KIND_INPUT || kind == KIND_TEXTURE)) {
			own.Usage = kind == KIND_INPUT ? D3DDECLUSAGE_COLOR : D3DDECLUSAGE_TEXCOORD;
			own.UsageIndex = number;
		} else if (!declared && output && !pixel && major < 3 && kind >= KIND_POSITION && kind <= KIND_OUTPUT) {
			own.Usage = kind == KIND_POSITION ? fixed[MIN(number, 2)] : kind == KIND_COLOR ? D3DDECLUSAGE_COLOR : D3DDECLUSAGE_TEXCOORD;
			own.UsageIndex = kind == KIND_POSITION ? 0 : number;
		} else {
			continue;
		}
		UINT same = 0;
		while (same < used && (found[same].Usage != own.Usage || found[same].UsageIndex != own.UsageIndex))
			++same;
		if (same == used && used < COUNT(found))
			found[used++] = own;
	}
	if (out)
		memcpy(out, found, used * sizeof *out);
	if (count)
		*count = used;
	return D3D_OK;
}

HRESULT WINAPI D3DXGetShaderInputSemantics(const DWORD *code, D3DXSEMANTIC *out, UINT *count)
{
	return list_semantics(code, FALSE, out, count);
}

HRESULT WINAPI D3DXGetShaderOutputSemantics(const DWORD *code, D3DXSEMANTIC *out, UINT *count)
{
	return list_semantics(code, TRUE, out, count);
}

HRESULT WINAPI D3DXGetShaderSamplers(const DWORD *code, const char **samplers, UINT *count)
{
	const BYTE *data;
	UINT size, used = 0;
	if (!code)
		return D3DERR_INVALIDCALL;
	if (D3DXFindShaderComment(code, TABLE_TAG, (const void **)&data, &size) == D3D_OK && size >= sizeof(D3DXSHADER_CONSTANTTABLE)) {
		const D3DXSHADER_CONSTANTTABLE *const table = (const void *)data;
		const D3DXSHADER_CONSTANTINFO *const constants = (const void *)(data + table->ConstantInfo);
		for (UINT index = 0; index < table->Constants && table->ConstantInfo + (index + 1) * sizeof *constants <= size; ++index)
			if (constants[index].RegisterSet == D3DXRS_SAMPLER) {
				if (samplers)
					samplers[used] = (const char *)data + constants[index].Name;
				++used;
			}
	}
	if (count)
		*count = used;
	return D3D_OK;
}

/* The best a device has, by the capabilities that tell the profiles of shader model 2 apart. */
const char *WINAPI D3DXGetPixelShaderProfile(IDirect3DDevice9 *device)
{
	D3DCAPS9 caps;
	if (!device || FAILED(IDirect3DDevice9_GetDeviceCaps(device, &caps)))
		return NULL;
	const D3DPSHADERCAPS2_0 *const more = &caps.PS20Caps;
	switch (caps.PixelShaderVersion & 0xffff) {
	case 0x101: return "ps_1_1";
	case 0x102: return "ps_1_2";
	case 0x103: return "ps_1_3";
	case 0x104: return "ps_1_4";
	case 0x300: return "ps_3_0";
	case 0x200:
		if (more->NumTemps >= 22 && more->Caps & D3DPS20CAPS_ARBITRARYSWIZZLE && more->Caps & D3DPS20CAPS_GRADIENTINSTRUCTIONS &&
			more->Caps & D3DPS20CAPS_PREDICATION && more->Caps & D3DPS20CAPS_NODEPENDENTREADLIMIT && more->Caps & D3DPS20CAPS_NOTEXINSTRUCTIONLIMIT)
			return "ps_2_a";
		if (more->NumTemps >= 32 && more->Caps & D3DPS20CAPS_NOTEXINSTRUCTIONLIMIT)
			return "ps_2_b";
		return "ps_2_0";
	}
	return NULL;
}

const char *WINAPI D3DXGetVertexShaderProfile(IDirect3DDevice9 *device)
{
	D3DCAPS9 caps;
	if (!device || FAILED(IDirect3DDevice9_GetDeviceCaps(device, &caps)))
		return NULL;
	switch (caps.VertexShaderVersion & 0xffff) {
	case 0x101: return "vs_1_1";
	case 0x300: return "vs_3_0";
	case 0x200:
		return caps.VS20Caps.NumTemps >= 13 && caps.VS20Caps.DynamicFlowControlDepth == 24 && caps.VS20Caps.Caps & D3DPS20CAPS_PREDICATION ? "vs_2_a" : "vs_2_0";
	}
	return NULL;
}

/* Programs that the processor runs to fill textures, and pieces of shaders that a linker joins, have no compiler here. */

HRESULT WINAPI D3DXCreateTextureShader(const DWORD *code, ID3DXTextureShader **out)
{
	if (!code || !out)
		return D3DERR_INVALIDCALL;
	*out = NULL;
	return E_NOTIMPL;
}

HRESULT WINAPI D3DXFillTextureTX(IDirect3DTexture9 *texture, ID3DXTextureShader *shader)
{
	return texture && shader ? E_NOTIMPL : D3DERR_INVALIDCALL;
}

HRESULT WINAPI D3DXFillCubeTextureTX(IDirect3DCubeTexture9 *texture, ID3DXTextureShader *shader)
{
	return texture && shader ? E_NOTIMPL : D3DERR_INVALIDCALL;
}

HRESULT WINAPI D3DXFillVolumeTextureTX(IDirect3DVolumeTexture9 *texture, ID3DXTextureShader *shader)
{
	return texture && shader ? E_NOTIMPL : D3DERR_INVALIDCALL;
}

HRESULT WINAPI D3DXCreateFragmentLinkerEx(IDirect3DDevice9 *device, UINT size, DWORD flags, ID3DXFragmentLinker **out)
{
	(void)size;
	(void)flags;
	if (!device || !out)
		return D3DERR_INVALIDCALL;
	*out = NULL;
	return E_NOTIMPL;
}

HRESULT WINAPI D3DXCreateFragmentLinker(IDirect3DDevice9 *device, UINT size, ID3DXFragmentLinker **out)
{
	return D3DXCreateFragmentLinkerEx(device, size, 0, out);
}
