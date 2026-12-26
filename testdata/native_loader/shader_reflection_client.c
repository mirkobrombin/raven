/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* What the shader compiler's library tells of a shader: its parts, its description, and that of one it compiled itself. */
#include <windows.h>
#include <initguid.h>
#include <d3dcompiler.h>
#include <d3d11shader.h>
#include "measured_lines.h"
#include "reflected_shaders.h"
#include "reflected_code.inc"
#ifndef SHOW_LINES
#include "shader_reflection_answers.inc"
#endif

DEFINE_GUID(own_reflection, 0x8d536ca1, 0x0cca, 0x4956, 0xa8, 0x37, 0x78, 0x69, 0x63, 0x75, 0x55, 0x84);
DEFINE_GUID(older_reflection, 0x0a233719, 0x3960, 0x4578, 0x9d, 0x7c, 0x20, 0x3b, 0x8b, 0x1d, 0x9c, 0xc1);

static pD3DCompile compile;
static HRESULT (WINAPI *reflect)(const void *, SIZE_T, REFIID, void **);
static HRESULT (WINAPI *blob_part)(const void *, SIZE_T, D3D_BLOB_PART, UINT, ID3DBlob **);
static HRESULT (WINAPI *strip)(const void *, SIZE_T, UINT, ID3DBlob **);
static HRESULT (WINAPI *set_blob_part)(const void *, SIZE_T, D3D_BLOB_PART, UINT, const void *, SIZE_T, ID3DBlob **);
static HRESULT (WINAPI *get_part)(const void *, SIZE_T, ID3DBlob **);

/* A container carries the sum of all behind its first five words: MD5, but with the length around the end of the last block. */
static void seal(DWORD *words, UINT size)
{
	struct { ULONG bits[2], sum[4]; BYTE room[88]; } state;
	void (WINAPI *begin)(void *) = (void *)GetProcAddress(LoadLibraryA("advapi32.dll"), "MD5Init");
	void (WINAPI *add)(void *, const void *, UINT) = (void *)GetProcAddress(LoadLibraryA("advapi32.dll"), "MD5Update");
	const BYTE *const from = (const BYTE *)(words + 5);
	const UINT length = size - 20, whole = length & ~63u, left = length & 63;
	BYTE block[128] = {0};
	const UINT bits = length * 8, end = bits >> 2 | 1;
	begin(&state);
	add(&state, from, whole);
	if (left >= 56) {
		memcpy(block, from + whole, left);
		block[left] = 0x80;
		memcpy(block + 64, &bits, 4);
		memcpy(block + 124, &end, 4);
		add(&state, block, 128);
	} else {
		memcpy(block, &bits, 4);
		memcpy(block + 4, from + whole, left);
		block[4 + left] = 0x80;
		memcpy(block + 60, &end, 4);
		add(&state, block, 64);
	}
	memcpy(words + 1, state.sum, 16);
}

/* The places of whole parts, told by the four letters each begins with. */
static void show_container(ID3DBlob *blob)
{
	const DWORD *const words = blob->lpVtbl->GetBufferPointer(blob);
	const UINT size = (UINT)blob->lpVtbl->GetBufferSize(blob);
	note(" size %d", size);
	if (size >= 32 && words[0] == 0x43425844) {
		note(" of %d one %d", words[6], words[5]);
		for (UINT part = 0; part < words[7]; ++part) {
			const DWORD *const own = (const DWORD *)((const BYTE *)words + words[8 + part]);
			char tag[5] = {0};
			memcpy(tag, own, 4);
			note(" %s", tag);
			note(" %d", own[1]);
		}
	} else if (size >= 4)
		note(" starts %x", words[0]);
	blob->lpVtbl->Release(blob);
}

static void parts(int which)
{
	const void *const code = reflected_code + reflected_places[which];
	const SIZE_T size = (reflected_places[which + 1] - reflected_places[which]) * 4;
	static const UINT kinds[] = {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 0x8000, 0x8001, 0x8002, 0x8003, 0x8004, 0xffffffff};
	for (int kind = 0; kind < ARRAYSIZE(kinds); ++kind) {
		ID3DBlob *blob = (ID3DBlob *)1;
		const HRESULT status = blob_part(code, size, kinds[kind], 0, &blob);
		note("part %s %x", reflected_shaders[which].name, kinds[kind]);
		note(" %x %s", (UINT)status, blob == (ID3DBlob *)1 ? "kept" : blob ? "given" : "none");
		if (SUCCEEDED(status) && blob && blob != (ID3DBlob *)1)
			show_container(blob);
		note("\n");
	}
	for (UINT flags = 0; flags < 16; ++flags) {
		ID3DBlob *blob = (ID3DBlob *)1;
		const HRESULT status = strip(code, size, flags, &blob);
		note("strip %s %x", reflected_shaders[which].name, flags);
		note(" %x %s", (UINT)status, blob == (ID3DBlob *)1 ? "kept" : blob ? "given" : "none");
		if (SUCCEEDED(status) && blob && blob != (ID3DBlob *)1)
			show_container(blob);
		note("\n");
	}
}

static void refusals(void)
{
	const BYTE *const code = (const BYTE *)(reflected_code + reflected_places[0]);
	const SIZE_T size = (reflected_places[1] - reflected_places[0]) * 4;
	static DWORD broken[4096];
	static const SIZE_T sizes[] = {0, 4, 27, 28, 31, 32, 36, 64, 100};
	ID3DBlob *blob;
	void *made;
	for (int at = 0; at < ARRAYSIZE(sizes); ++at) {
		blob = (ID3DBlob *)1;
		note("short %d", (int)sizes[at]);
		note(" part %x %d", (UINT)blob_part(code, sizes[at], D3D_BLOB_INPUT_SIGNATURE_BLOB, 0, &blob), blob == (ID3DBlob *)1);
		blob = (ID3DBlob *)1;
		note(" strip %x %d", (UINT)strip(code, sizes[at], 1, &blob), blob == (ID3DBlob *)1);
		made = (void *)1;
		note(" reflect %x %d\n", (UINT)reflect(code, sizes[at], &own_reflection, &made), made == (void *)1);
	}
	blob = (ID3DBlob *)1;
	note("longer %x", (UINT)blob_part(code, size + 1, D3D_BLOB_INPUT_SIGNATURE_BLOB, 0, &blob));
	note(" flags %x", (UINT)blob_part(code, size, D3D_BLOB_INPUT_SIGNATURE_BLOB, 1, &blob));
	note(" no data %x", (UINT)blob_part(NULL, size, D3D_BLOB_INPUT_SIGNATURE_BLOB, 0, &blob));
	note(" no place %x", (UINT)blob_part(code, size, D3D_BLOB_INPUT_SIGNATURE_BLOB, 0, NULL));
	note(" strip %x", (UINT)strip(NULL, size, 0, &blob));
	note(" %x\n", (UINT)strip(code, size, 0, NULL));
	static const char *const names[] = {"D3DGetInputSignatureBlob", "D3DGetOutputSignatureBlob", "D3DGetInputAndOutputSignatureBlob", "D3DGetDebugInfo"};
	for (int at = 0; at < ARRAYSIZE(names); ++at) {
		get_part = (void *)GetProcAddress(GetModuleHandleA("d3dcompiler_47.dll"), names[at]);
		blob = (ID3DBlob *)1;
		note("%s %x", names[at], (UINT)get_part(code, size, &blob));
		note(" %d", blob == (ID3DBlob *)1);
		note(" %x", (UINT)get_part(NULL, size, &blob));
		note(" %x", (UINT)get_part(code, 8, &blob));
		note(" %x\n", (UINT)get_part(code, size, NULL));
	}
	/* A container with a wrong word at each of its first places. */
	for (UINT word = 0; word < 12; ++word) {
		memcpy(broken, code, size);
		broken[word] ^= 1;
		blob = NULL;
		note("broken %d part %x", word, (UINT)blob_part(broken, size, D3D_BLOB_INPUT_SIGNATURE_BLOB, 0, &blob));
		note(" strip %x", (UINT)strip(broken, size, 0, &blob));
		made = NULL;
		note(" reflect %x\n", (UINT)reflect(broken, size, &own_reflection, &made));
	}
	/* The same behind a right sum. */
	for (UINT word = 5; word < 12; ++word)
		for (int more = -1; more < 2; more += 2) {
			memcpy(broken, code, size);
			broken[word] += more;
			seal(broken, (UINT)size);
			blob = NULL;
			note("changed %d %d", word, more);
			note(" part %x", (UINT)blob_part(broken, size, D3D_BLOB_INPUT_SIGNATURE_BLOB, 0, &blob));
			note(" strip %x", (UINT)strip(broken, size, 0, &blob));
			made = NULL;
			note(" reflect %x\n", (UINT)reflect(broken, size, &own_reflection, &made));
		}
	/* A part whose letters nobody knows, one after the other. */
	for (UINT part = 0; part < 5; ++part) {
		memcpy(broken, code, size);
		*(DWORD *)((BYTE *)broken + broken[8 + part]) = 0x58585858;
		seal(broken, (UINT)size);
		note("without %d", part);
		for (int kind = 0; kind < 4; ++kind)
			note(" %x", (UINT)blob_part(broken, size, kind, 0, &blob));
		note(" strip %x", (UINT)strip(broken, size, 0, &blob));
		made = NULL;
		note(" reflect %x\n", (UINT)reflect(broken, size, &own_reflection, &made));
	}
	/* Parts in another order, with room between them, behind the last, twice under one name, and no sum at all. */
	for (int way = 0; way < 6; ++way) {
		memset(broken, 0, sizeof broken);
		UINT whole = (UINT)size;
		const DWORD *const from = (const DWORD *)code;
		if (way == 1 || way == 2) {
			/* The first two parts change places, in the table alone or altogether. */
			memcpy(broken, code, size);
			broken[8] = from[9];
			broken[9] = from[8];
			if (way == 2) {
				const UINT first = from[9] - from[8], second = from[10] - from[9];
				memcpy((BYTE *)broken + from[8], code + from[9], second);
				memcpy((BYTE *)broken + from[8] + second, code + from[8], first);
				broken[8] = from[8];
				broken[9] = from[8] + second;
			}
		} else if (way == 3) {
			/* Four bytes more before the second part. */
			memcpy(broken, code, from[9]);
			memcpy((BYTE *)broken + from[9] + 4, code + from[9], size - from[9]);
			for (int part = 1; part < 5; ++part)
				broken[8 + part] += 4;
			whole += 4;
		} else if (way == 4) {
			memcpy(broken, code, size);
			whole += 4;
		} else if (way == 5) {
			memcpy(broken, code, size);
			*(DWORD *)((BYTE *)broken + broken[8]) = *(const DWORD *)(code + from[9]);
		} else {
			memcpy(broken, code, size);
			memset(broken + 1, 0, 16);
		}
		if (way) {
			broken[6] = whole;
			seal(broken, whole);
		}
		blob = NULL;
		note("arranged %d", way);
		const HRESULT status = blob_part(broken, whole, D3D_BLOB_INPUT_SIGNATURE_BLOB, 0, &blob);
		note(" part %x", (UINT)status);
		if (SUCCEEDED(status) && blob)
			show_container(blob);
		note(" strip %x", (UINT)strip(broken, whole, 0, &blob));
		made = NULL;
		note(" reflect %x\n", (UINT)reflect(broken, whole, &own_reflection, &made));
	}
	made = (void *)1;
	note("reflect no place %x", (UINT)reflect(code, size, &own_reflection, NULL));
	note(" no data %x", (UINT)reflect(NULL, size, &own_reflection, &made));
	note(" as unknown %x", (UINT)reflect(code, size, &IID_IUnknown, &made));
	note(" %d", made == (void *)1);
	made = (void *)1;
	note(" older %x", (UINT)reflect(code, size, &older_reflection, &made));
	note(" %d\n", made == (void *)1);
	static const BYTE own[] = "a word of our own";
	static const UINT kinds[] = {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 0x8000, 0x8001, 0x8002};
	for (int kind = 0; kind < ARRAYSIZE(kinds); ++kind) {
		blob = NULL;
		const HRESULT status = set_blob_part(code, size, kinds[kind], 0, own, sizeof own, &blob);
		note("set %x %x", kinds[kind], (UINT)status);
		if (SUCCEEDED(status) && blob)
			show_container(blob);
		note("\n");
	}
	note("set refused %x", (UINT)set_blob_part(NULL, size, D3D_BLOB_PRIVATE_DATA, 0, own, sizeof own, &blob));
	note(" %x", (UINT)set_blob_part(code, size, D3D_BLOB_PRIVATE_DATA, 1, own, sizeof own, &blob));
	note(" %x", (UINT)set_blob_part(code, size, D3D_BLOB_PRIVATE_DATA, 0, NULL, 4, &blob));
	note(" %x", (UINT)set_blob_part(code, size, D3D_BLOB_PRIVATE_DATA, 0, own, 0, &blob));
	note(" %x\n", (UINT)set_blob_part(code, size, D3D_BLOB_PRIVATE_DATA, 0, own, sizeof own, NULL));
}

static const char *text_of(const char *text)
{
	return text ? text : "(none)";
}

static void show_type(ID3D11ShaderReflectionType *type, int depth)
{
	D3D11_SHADER_TYPE_DESC desc = {0};
	const HRESULT status = type->lpVtbl->GetDesc(type, &desc);
	if (FAILED(status)) {
		note(" type %x", (UINT)status);
		return;
	}
	note(" [%d %d", desc.Class, desc.Type);
	note(" %dx%d", desc.Rows, desc.Columns);
	note(" of %d members %d at %d", desc.Elements, desc.Members, desc.Offset);
	note(" %s", text_of(desc.Name));
	note(" interfaces %d", type->lpVtbl->GetNumInterfaces(type));
	ID3D11ShaderReflectionType *const base = type->lpVtbl->GetBaseClass(type), *const under = type->lpVtbl->GetSubType(type);
	D3D11_SHADER_TYPE_DESC other = {0};
	note(" base %s", !base ? "null" : FAILED(base->lpVtbl->GetDesc(base, &other)) ? "refused" : text_of(other.Name));
	other.Name = NULL;
	note(" sub %s", !under ? "null" : FAILED(under->lpVtbl->GetDesc(under, &other)) ? "refused" : text_of(other.Name));
	for (UINT member = 0; member < desc.Members && depth < 4; ++member) {
		note(" %s", text_of(type->lpVtbl->GetMemberTypeName(type, member)));
		show_type(type->lpVtbl->GetMemberTypeByIndex(type, member), depth + 1);
	}
	note("]");
}

static void show_parameter(const char *kind, UINT index, const D3D11_SIGNATURE_PARAMETER_DESC *desc)
{
	note("  %s %d", kind, index);
	note(" %s%d", text_of(desc->SemanticName), desc->SemanticIndex);
	note(" register %d value %d", desc->Register, desc->SystemValueType);
	note(" type %d mask %x", desc->ComponentType, desc->Mask);
	note(" uses %x stream %d", desc->ReadWriteMask, desc->Stream);
	note(" least %d\n", desc->MinPrecision);
}

/* What stands in a description whatever instructions the compiler chose; with `counts` also those. */
static void describe(const char *name, ID3D11ShaderReflection *own, BOOL counts)
{
	D3D11_SHADER_DESC desc;
	memset(&desc, 0xcc, sizeof desc);
	note("%s desc %x", name, (UINT)own->lpVtbl->GetDesc(own, &desc));
	note(" version %x flags %x", desc.Version, desc.Flags);
	note(" buffers %d bound %d", desc.ConstantBuffers, desc.BoundResources);
	note(" in %d out %d", desc.InputParameters, desc.OutputParameters);
	note(" patch %d", desc.PatchConstantParameters);
	note(" top %d most %d", desc.GSOutputTopology, desc.GSMaxOutputVertexCount);
	note(" primitive %d points %d", desc.InputPrimitive, desc.cControlPoints);
	note(" instances %d", desc.cGSInstanceCount);
	note(" hull %d %d %d\n", desc.HSOutputPrimitive, desc.HSPartitioning, desc.TessellatorDomain);
	UINT x = 77, y = 77, z = 77;
	const UINT total = own->lpVtbl->GetThreadGroupSize(own, &x, &y, &z);
	note("%s group %d", name, total);
	note(" %d %d %d", x, y, z);
	D3D_FEATURE_LEVEL level = 0;
	note(" level %x", (UINT)own->lpVtbl->GetMinFeatureLevel(own, &level));
	note(" %x", level);
	note(" primitive %d", own->lpVtbl->GetGSInputPrimitive(own));
	note(" slots %d", own->lpVtbl->GetNumInterfaceSlots(own));
	const UINT64 needs = own->lpVtbl->GetRequiresFlags(own);
	note(" needs %x\n", (UINT)needs);
	if (counts) {
		note("%s counts %d", name, desc.InstructionCount);
		note(" temps %d %d", desc.TempRegisterCount, desc.TempArrayCount);
		note(" defs %d dcls %d", desc.DefCount, desc.DclCount);
		note(" textures %d %d %d", desc.TextureNormalInstructions, desc.TextureLoadInstructions, desc.TextureCompInstructions);
		note(" %d %d", desc.TextureBiasInstructions, desc.TextureGradientInstructions);
		note(" math %d %d %d", desc.FloatInstructionCount, desc.IntInstructionCount, desc.UintInstructionCount);
		note(" flow %d %d", desc.StaticFlowControlCount, desc.DynamicFlowControlCount);
		note(" macros %d arrays %d", desc.MacroInstructionCount, desc.ArrayInstructionCount);
		note(" cut %d emit %d", desc.CutInstructionCount, desc.EmitInstructionCount);
		note(" waits %d locked %d", desc.cBarrierInstructions, desc.cInterlockedInstructions);
		note(" stores %d", desc.cTextureStoreInstructions);
		note(" moves %d", own->lpVtbl->GetMovInstructionCount(own));
		note(" %d", own->lpVtbl->GetMovcInstructionCount(own));
		note(" %d", own->lpVtbl->GetConversionInstructionCount(own));
		note(" %d", own->lpVtbl->GetBitwiseInstructionCount(own));
		note(" samples %d\n", own->lpVtbl->IsSampleFrequencyShader(own));
	}
	for (UINT index = 0; index <= desc.BoundResources && index < 32; ++index) {
		D3D11_SHADER_INPUT_BIND_DESC bound = {0};
		const HRESULT status = own->lpVtbl->GetResourceBindingDesc(own, index, &bound);
		note("  bound %d %x", index, (UINT)status);
		if (SUCCEEDED(status)) {
			note(" %s kind %d", text_of(bound.Name), bound.Type);
			note(" at %d count %d", bound.BindPoint, bound.BindCount);
			note(" flags %x gives %d", bound.uFlags, bound.ReturnType);
			note(" shape %d samples %d", bound.Dimension, bound.NumSamples);
			D3D11_SHADER_INPUT_BIND_DESC again = {0};
			note(" named %x", (UINT)own->lpVtbl->GetResourceBindingDescByName(own, bound.Name, &again));
			note(" %d", again.Type == bound.Type && again.BindPoint == bound.BindPoint);
		}
		note("\n");
	}
	for (UINT index = 0; index <= desc.ConstantBuffers && index < 32; ++index) {
		ID3D11ShaderReflectionConstantBuffer *const buffer = own->lpVtbl->GetConstantBufferByIndex(own, index);
		D3D11_SHADER_BUFFER_DESC held = {0};
		const HRESULT status = buffer->lpVtbl->GetDesc(buffer, &held);
		note("  buffer %d %x", index, (UINT)status);
		if (FAILED(status)) {
			note("\n");
			continue;
		}
		note(" %s kind %d", text_of(held.Name), held.Type);
		note(" variables %d size %d flags %x\n", held.Variables, held.Size, held.uFlags);
		for (UINT place = 0; place < held.Variables; ++place) {
			ID3D11ShaderReflectionVariable *const variable = buffer->lpVtbl->GetVariableByIndex(buffer, place);
			D3D11_SHADER_VARIABLE_DESC one = {0};
			note("    %x", (UINT)variable->lpVtbl->GetDesc(variable, &one));
			note(" %s at %d size %d", text_of(one.Name), one.StartOffset, one.Size);
			note(" flags %x", one.uFlags);
			note(" texture %d %d", one.StartTexture, one.TextureSize);
			note(" sampler %d %d", one.StartSampler, one.SamplerSize);
			note(" slot %d", variable->lpVtbl->GetInterfaceSlot(variable, 0));
			if (one.DefaultValue)
				note(" default %x", *(const UINT *)one.DefaultValue);
			note(" home %d", variable->lpVtbl->GetBuffer(variable) == buffer);
			note(" found %d", own->lpVtbl->GetVariableByName(own, one.Name) == variable);
			show_type(variable->lpVtbl->GetType(variable), 0);
			note("\n");
		}
	}
	D3D11_SIGNATURE_PARAMETER_DESC parameter;
	for (UINT index = 0; index < desc.InputParameters && index < 32; ++index)
		if (SUCCEEDED(own->lpVtbl->GetInputParameterDesc(own, index, &parameter)))
			show_parameter("in", index, &parameter);
	for (UINT index = 0; index < desc.OutputParameters && index < 32; ++index)
		if (SUCCEEDED(own->lpVtbl->GetOutputParameterDesc(own, index, &parameter)))
			show_parameter("out", index, &parameter);
	for (UINT index = 0; index < desc.PatchConstantParameters && index < 32; ++index)
		if (SUCCEEDED(own->lpVtbl->GetPatchConstantParameterDesc(own, index, &parameter)))
			show_parameter("patch", index, &parameter);
}

/* The words of the statistics, each told by a number of its own: which answer comes from which. */
static void statistics(void)
{
	static DWORD copy[4096];
	static const int which[] = {0, 5, 8};
	for (int at = 0; at < ARRAYSIZE(which); ++at) {
		const UINT count = reflected_places[which[at] + 1] - reflected_places[which[at]];
		memcpy(copy, reflected_code + reflected_places[which[at]], count * 4);
		for (UINT part = 0; part < copy[7]; ++part) {
			DWORD *const own = copy + copy[8 + part] / 4;
			if (own[0] == 0x54415453) {
				note("statistics of %d words\n", own[1] / 4);
				for (UINT word = 0; word < own[1] / 4; ++word)
					own[2 + word] = 100 + word;
			}
		}
		seal(copy, count * 4);
		ID3D11ShaderReflection *own = NULL;
		if (SUCCEEDED(reflect(copy, count * 4, &own_reflection, (void **)&own))) {
			describe("numbered", own, TRUE);
			own->lpVtbl->Release(own);
		} else
			note("numbered refused\n");
	}
}

/* Questions that have no answer. */
static void nothing(void)
{
	ID3D11ShaderReflection *own = NULL;
	reflect(reflected_code + reflected_places[1], (reflected_places[2] - reflected_places[1]) * 4, &own_reflection, (void **)&own);
	D3D11_SIGNATURE_PARAMETER_DESC parameter;
	D3D11_SHADER_INPUT_BIND_DESC bound;
	void *face = (void *)1;
	note("no desc %x", (UINT)own->lpVtbl->GetDesc(own, NULL));
	note(" in %x %x", (UINT)own->lpVtbl->GetInputParameterDesc(own, 0, NULL), (UINT)own->lpVtbl->GetInputParameterDesc(own, 99, &parameter));
	note(" out %x %x", (UINT)own->lpVtbl->GetOutputParameterDesc(own, 0, NULL), (UINT)own->lpVtbl->GetOutputParameterDesc(own, 99, &parameter));
	note(" patch %x %x", (UINT)own->lpVtbl->GetPatchConstantParameterDesc(own, 0, NULL), (UINT)own->lpVtbl->GetPatchConstantParameterDesc(own, 0, &parameter));
	note(" bound %x %x", (UINT)own->lpVtbl->GetResourceBindingDesc(own, 0, NULL), (UINT)own->lpVtbl->GetResourceBindingDesc(own, 99, &bound));
	note(" named %x", (UINT)own->lpVtbl->GetResourceBindingDescByName(own, NULL, &bound));
	note(" %x", (UINT)own->lpVtbl->GetResourceBindingDescByName(own, "none", &bound));
	note(" %x\n", (UINT)own->lpVtbl->GetResourceBindingDescByName(own, "first", NULL));
	note("faces %x", (UINT)own->lpVtbl->QueryInterface(own, &IID_IUnknown, &face));
	if (face && face != (void *)1)
		((IUnknown *)face)->lpVtbl->Release(face);
	face = (void *)1;
	note(" %x", (UINT)own->lpVtbl->QueryInterface(own, &older_reflection, &face));
	note(" %d\n", face == (void *)1);
	note("level %x", (UINT)own->lpVtbl->GetMinFeatureLevel(own, NULL));
	note(" group %d\n", own->lpVtbl->GetThreadGroupSize(own, NULL, NULL, NULL));
	ID3D11ShaderReflectionConstantBuffer *const none = own->lpVtbl->GetConstantBufferByIndex(own, 99), *const first = own->lpVtbl->GetConstantBufferByName(own, "first");
	note("same %d", none == own->lpVtbl->GetConstantBufferByName(own, "none"));
	note(" %d", none == own->lpVtbl->GetConstantBufferByName(own, NULL));
	D3D11_SHADER_BUFFER_DESC held;
	note(" desc %x %x\n", (UINT)none->lpVtbl->GetDesc(none, &held), (UINT)first->lpVtbl->GetDesc(first, NULL));
	ID3D11ShaderReflectionVariable *const lost = none->lpVtbl->GetVariableByIndex(none, 0), *const parts = first->lpVtbl->GetVariableByName(first, "parts");
	note("lost %d", lost == first->lpVtbl->GetVariableByIndex(first, 99));
	note(" %d", lost == first->lpVtbl->GetVariableByName(first, "none"));
	note(" %d", lost == first->lpVtbl->GetVariableByName(first, NULL));
	note(" %d", lost == own->lpVtbl->GetVariableByName(own, "none"));
	note(" %d", lost == own->lpVtbl->GetVariableByName(own, NULL));
	D3D11_SHADER_VARIABLE_DESC one;
	note(" desc %x %x", (UINT)lost->lpVtbl->GetDesc(lost, &one), (UINT)parts->lpVtbl->GetDesc(parts, NULL));
	note(" home %d", lost->lpVtbl->GetBuffer(lost) == none);
	note(" slot %d %d\n", lost->lpVtbl->GetInterfaceSlot(lost, 0), parts->lpVtbl->GetInterfaceSlot(parts, 5));
	ID3D11ShaderReflectionType *const dummy = lost->lpVtbl->GetType(lost), *const type = parts->lpVtbl->GetType(parts);
	D3D11_SHADER_TYPE_DESC desc;
	ID3D11ShaderReflectionType *types[] = {dummy, type};
	for (int at = 0; at < 2; ++at) {
		ID3D11ShaderReflectionType *const it = types[at];
		note("type %d desc %x", at, (UINT)it->lpVtbl->GetDesc(it, NULL));
		note(" %x", (UINT)it->lpVtbl->GetDesc(it, &desc));
		note(" member %d", it->lpVtbl->GetMemberTypeByIndex(it, 99) == dummy);
		note(" %d", it->lpVtbl->GetMemberTypeByName(it, "none") == dummy);
		note(" %d", it->lpVtbl->GetMemberTypeByName(it, NULL) == dummy);
		note(" named %s", text_of(it->lpVtbl->GetMemberTypeName(it, 99)));
		note(" %s", text_of(it->lpVtbl->GetMemberTypeName(it, 0)));
		note(" equal %x", (UINT)it->lpVtbl->IsEqual(it, it));
		note(" %x", (UINT)it->lpVtbl->IsEqual(it, types[!at]));
		/* Nothing but the empty type takes no other type at all. */
		if (!at)
			note(" %x", (UINT)it->lpVtbl->IsEqual(it, NULL));
		ID3D11ShaderReflectionType *const under = it->lpVtbl->GetSubType(it), *const base = it->lpVtbl->GetBaseClass(it), *const face1 = it->lpVtbl->GetInterfaceByIndex(it, 0);
		note(" sub %s", !under ? "null" : under == dummy ? "dummy" : "other");
		note(" base %s", !base ? "null" : base == dummy ? "dummy" : "other");
		note(" face %s", !face1 ? "null" : face1 == dummy ? "dummy" : "other");
		note(" %d", it->lpVtbl->GetNumInterfaces(it));
		note(" of %x", (UINT)it->lpVtbl->IsOfType(it, it));
		note(" %x", (UINT)it->lpVtbl->IsOfType(it, types[!at]));
		if (!at)
			note(" %x", (UINT)it->lpVtbl->IsOfType(it, NULL));
		note(" has %x", (UINT)it->lpVtbl->ImplementsInterface(it, it));
		if (!at)
			note(" %x", (UINT)it->lpVtbl->ImplementsInterface(it, NULL));
		note("\n");
	}
	own->lpVtbl->Release(own);
}

__declspec(dllexport) void raven_entry(void)
{
#ifndef SHOW_LINES
	measured_sums = answers;
	measured_count = ARRAYSIZE(answers);
#endif
	const HMODULE library = LoadLibraryA("d3dcompiler_47.dll");
	compile = (void *)GetProcAddress(library, "D3DCompile");
	reflect = (void *)GetProcAddress(library, "D3DReflect");
	blob_part = (void *)GetProcAddress(library, "D3DGetBlobPart");
	strip = (void *)GetProcAddress(library, "D3DStripShader");
	set_blob_part = (void *)GetProcAddress(library, "D3DSetBlobPart");
	refusals();
	nothing();
	statistics();
	for (int at = 0; at < ARRAYSIZE(reflected_shaders); ++at) {
		ID3D11ShaderReflection *own = NULL;
		parts(at);
		const HRESULT status = reflect(reflected_code + reflected_places[at], (reflected_places[at + 1] - reflected_places[at]) * 4, &own_reflection, (void **)&own);
		note("reflect %s %x\n", reflected_shaders[at].name, (UINT)status);
		if (own) {
			describe(reflected_shaders[at].name, own, TRUE);
			own->lpVtbl->Release(own);
		}
	}
	/* The compiler has no interfaces, second streams, doubles, checks of tiled resources or msad4 yet, and lists no number of a primitive. */
	static const char *const left_out[] = {"geometry", "lines", "compute", "classes", "pointers", "sums", "mapped"};
	for (int at = 0; at < ARRAYSIZE(reflected_shaders); ++at) {
		BOOL known = TRUE;
		for (int index = 0; index < ARRAYSIZE(left_out); ++index)
			known = known && lstrcmpA(left_out[index], reflected_shaders[at].name);
		if (!known)
			continue;
		ID3DBlob *code = NULL;
		const char *const text = reflected_shaders[at].source;
		const HRESULT status = compile(text, lstrlenA(text), "own", NULL, NULL, "main", reflected_shaders[at].target, 0, 0, &code, NULL);
		note("compile %s %x\n", reflected_shaders[at].name, (UINT)status);
		ID3D11ShaderReflection *own = NULL;
		if (code && SUCCEEDED(reflect(code->lpVtbl->GetBufferPointer(code), code->lpVtbl->GetBufferSize(code), &own_reflection, (void **)&own))) {
			describe(reflected_shaders[at].name, own, FALSE);
			own->lpVtbl->Release(own);
		}
		if (code)
			code->lpVtbl->Release(code);
	}
	measured_end();
}
