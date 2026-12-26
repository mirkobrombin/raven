/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* What Direct3D 10 tells of shaders, in the shapes that came before those of Direct3D 11, and which shape each compiler gives. */
#define COBJMACROS
#include <windows.h>
#include <initguid.h>
#include <d3d10.h>
#include <d3d10_1shader.h>
#include "measured_lines.h"
#include "reflected_shaders.h"
#include "reflected_code.inc"
#ifndef SHOW_LINES
#include "shader_reflection10_answers.inc"
#endif

typedef HRESULT (WINAPI *reflect_by_face)(const void *, SIZE_T, REFIID, void **);
typedef HRESULT (WINAPI *reflect_code)(const void *, SIZE_T, void **);

static const char *text_of(const char *text) { return text ? text : "(null)"; }

static void show_type(ID3D10ShaderReflectionType *type, int depth)
{
	struct { D3D10_SHADER_TYPE_DESC desc; UINT behind; } own;
	memset(&own, 0x5a, sizeof own);
	note(" type %x", (UINT)type->lpVtbl->GetDesc(type, &own.desc));
	note(" %d %d", own.desc.Class, own.desc.Type);
	note(" %dx%d", own.desc.Rows, own.desc.Columns);
	note(" of %d members %d at %d", own.desc.Elements, own.desc.Members, own.desc.Offset);
	note(" %x", own.behind);
	for (UINT at = 0; depth < 3 && at < own.desc.Members; ++at) {
		ID3D10ShaderReflectionType *const member = type->lpVtbl->GetMemberTypeByIndex(type, at);
		const char *const name = type->lpVtbl->GetMemberTypeName(type, at);
		note(" {%s", text_of(name));
		note(" %d", member == type->lpVtbl->GetMemberTypeByName(type, name));
		show_type(member, depth + 1);
		note("}");
	}
}

static void show_buffer(ID3D10ShaderReflectionConstantBuffer *buffer)
{
	D3D10_SHADER_BUFFER_DESC desc;
	memset(&desc, 0, sizeof desc);
	note("buffer %x", (UINT)buffer->lpVtbl->GetDesc(buffer, &desc));
	note(" %s", text_of(desc.Name));
	note(" type %d", desc.Type);
	note(" variables %d size %d flags %x\n", desc.Variables, desc.Size, desc.uFlags);
	for (UINT at = 0; at < desc.Variables; ++at) {
		ID3D10ShaderReflectionVariable *const variable = buffer->lpVtbl->GetVariableByIndex(buffer, at);
		struct { D3D10_SHADER_VARIABLE_DESC desc; UINT behind; } own;
		memset(&own, 0x5a, sizeof own);
		note(" variable %x", (UINT)variable->lpVtbl->GetDesc(variable, &own.desc));
		note(" %s", text_of(own.desc.Name));
		note(" at %d", own.desc.StartOffset);
		note(" size %d flags %x", own.desc.Size, own.desc.uFlags);
		if (own.desc.DefaultValue)
			note(" first %x", *(UINT *)own.desc.DefaultValue);
		note(" %x", own.behind);
		note(" %d", variable == buffer->lpVtbl->GetVariableByName(buffer, own.desc.Name));
		show_type(variable->lpVtbl->GetType(variable), 0);
		note("\n");
	}
}

static void show_parameter(const char *kind, HRESULT status, const D3D10_SIGNATURE_PARAMETER_DESC *desc)
{
	note("%s %x", kind, (UINT)status);
	note(" %s", text_of(desc->SemanticName));
	note("%d", desc->SemanticIndex);
	note(" register %d value %d", desc->Register, desc->SystemValueType);
	note(" kind %d", desc->ComponentType);
	note(" mask %x %x\n", desc->Mask, desc->ReadWriteMask);
}

static void show(ID3D10ShaderReflection *own)
{
	struct { D3D10_SHADER_DESC desc; UINT behind; } whole;
	memset(&whole, 0x5a, sizeof whole);
	note("desc %x", (UINT)ID3D10ShaderReflection_GetDesc(own, &whole.desc));
	note(" %x", (UINT)ID3D10ShaderReflection_GetDesc(own, NULL));
	const D3D10_SHADER_DESC *const desc = &whole.desc;
	note(" version %x flags %x", desc->Version, desc->Flags);
	note(" %s\n", text_of(desc->Creator));
	for (const UINT *word = &desc->Flags; word <= &whole.behind; ++word)
		note(" %x", *word);
	note("\n");
	for (UINT at = 0; at < desc->ConstantBuffers; ++at)
		show_buffer(ID3D10ShaderReflection_GetConstantBufferByIndex(own, at));
	for (UINT at = 0; at < desc->BoundResources + 1; ++at) {
		D3D10_SHADER_INPUT_BIND_DESC bound;
		memset(&bound, 0, sizeof bound);
		note("bound %x", (UINT)ID3D10ShaderReflection_GetResourceBindingDesc(own, at, &bound));
		note(" %s", text_of(bound.Name));
		note(" type %d", bound.Type);
		note(" at %d count %d", bound.BindPoint, bound.BindCount);
		note(" flags %x returns %d", bound.uFlags, bound.ReturnType);
		note(" shape %d samples %x\n", bound.Dimension, bound.NumSamples);
	}
	for (UINT at = 0; at < desc->InputParameters + 1; ++at) {
		D3D10_SIGNATURE_PARAMETER_DESC in;
		memset(&in, 0, sizeof in);
		const HRESULT status = ID3D10ShaderReflection_GetInputParameterDesc(own, at, &in);
		show_parameter("in", status, &in);
	}
	for (UINT at = 0; at < desc->OutputParameters + 1; ++at) {
		D3D10_SIGNATURE_PARAMETER_DESC out;
		memset(&out, 0, sizeof out);
		const HRESULT status = ID3D10ShaderReflection_GetOutputParameterDesc(own, at, &out);
		show_parameter("out", status, &out);
	}
	ID3D10ShaderReflection1 *newer = NULL;
	note("newer %x", (UINT)ID3D10ShaderReflection_QueryInterface(own, &IID_ID3D10ShaderReflection1, (void **)&newer));
	if (newer) {
		UINT counts[4] = {77, 77, 77, 77};
		D3D10_PRIMITIVE primitive = 77;
		BOOL level9 = 77, sample = 77;
		note(" same %d", (void *)newer == (void *)own);
		note(" counts %x", (UINT)newer->lpVtbl->GetMovInstructionCount(newer, &counts[0]));
		note(" %x", (UINT)newer->lpVtbl->GetMovcInstructionCount(newer, &counts[1]));
		note(" %x", (UINT)newer->lpVtbl->GetConversionInstructionCount(newer, &counts[2]));
		note(" %x", (UINT)newer->lpVtbl->GetBitwiseInstructionCount(newer, &counts[3]));
		note(": %d %d %d %d", counts[0], counts[1], counts[2], counts[3]);
		note(" primitive %x", (UINT)newer->lpVtbl->GetGSInputPrimitive(newer, &primitive));
		note(" %d", primitive);
		note(" level 9 %x", (UINT)newer->lpVtbl->IsLevel9Shader(newer, &level9));
		note(" %d", level9);
		note(" sample %x", (UINT)newer->lpVtbl->IsSampleFrequencyShader(newer, &sample));
		note(" %d", sample);
		note(" none %x", (UINT)newer->lpVtbl->GetMovInstructionCount(newer, NULL));
		D3D10_SHADER_INPUT_BIND_DESC bound;
		note(" named %x", (UINT)newer->lpVtbl->GetResourceBindingDescByName(newer, "nothing", &bound));
		ID3D10ShaderReflectionVariable *const lost = newer->lpVtbl->GetVariableByName(newer, "nothing");
		D3D10_SHADER_VARIABLE_DESC variable;
		note(" lost %x", (UINT)lost->lpVtbl->GetDesc(lost, &variable));
		newer->lpVtbl->Release(newer);
	}
	note("\n");
}

/* Which shape of the object each compiler answers with. */
static void faces(void)
{
	static const GUID face11 = {0x8d536ca1, 0x0cca, 0x4956, {0xa8, 0x37, 0x78, 0x69, 0x63, 0x75, 0x55, 0x84}};
	static const GUID face43 = {0x0a233719, 0x3960, 0x4578, {0x9d, 0x7c, 0x20, 0x3b, 0x8b, 0x1d, 0x9c, 0xc1}};
	static const GUID face42 = {0x17f27486, 0xa342, 0x4d10, {0x88, 0x42, 0xab, 0x08, 0x74, 0xe7, 0xf6, 0x70}};
	const struct { const char *name; const GUID *face; } all[] = {{"11", &face11}, {"43", &face43}, {"42", &face42}, {"10", &IID_ID3D10ShaderReflection},
		{"10.1", &IID_ID3D10ShaderReflection1}, {"any", &IID_IUnknown}};
	static const char *const libraries[] = {"d3dcompiler_47.dll", "d3dcompiler_43.dll", "d3dcompiler_42.dll", "d3dcompiler_41.dll", "d3dcompiler_40.dll", "d3dcompiler_39.dll",
		"d3dcompiler_36.dll", "d3dcompiler_33.dll"};
	for (int at = 0; at < ARRAYSIZE(libraries); ++at) {
		const HMODULE library = LoadLibraryA(libraries[at]);
		reflect_by_face reflect = (reflect_by_face)GetProcAddress(library, "D3DReflect");
		const BOOL by_code = !reflect;
		if (by_code)
			reflect = (reflect_by_face)GetProcAddress(library, "D3DReflectCode");
		note("%s %d %d:", libraries[at], !!library, by_code);
		for (int face = 0; reflect && face < ARRAYSIZE(all); ++face) {
			IUnknown *own = NULL;
			note(" %s", all[face].name);
			note(" %x", (UINT)reflect(reflected_code + reflected_places[1], (reflected_places[2] - reflected_places[1]) * 4, all[face].face, (void **)&own));
			for (int other = 0; own && other < ARRAYSIZE(all); ++other) {
				IUnknown *second = NULL;
				note(SUCCEEDED(IUnknown_QueryInterface(own, all[other].face, (void **)&second)) ? "+" : "-");
				if (second)
					IUnknown_Release(second);
			}
			if (own)
				IUnknown_Release(own);
		}
		note("\n");
	}
}

void raven_entry(void)
{
#ifndef SHOW_LINES
	measured_sums = answers;
	measured_count = ARRAYSIZE(answers);
#endif
	const reflect_code reflect = (reflect_code)GetProcAddress(LoadLibraryA("d3d10.dll"), "D3D10ReflectShader");
	faces();
	for (int at = 0; at < ARRAYSIZE(reflected_shaders); ++at) {
		ID3D10ShaderReflection *own = NULL;
		note("shader %s", reflected_shaders[at].name);
		note(" %x\n", (UINT)reflect(reflected_code + reflected_places[at], (reflected_places[at + 1] - reflected_places[at]) * 4, (void **)&own));
		if (own) {
			show(own);
			ID3D10ShaderReflection_Release(own);
		}
	}
	measured_end();
}
