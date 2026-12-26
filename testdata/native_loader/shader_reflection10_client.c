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
