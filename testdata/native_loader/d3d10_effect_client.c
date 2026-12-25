/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* What d3d10.dll makes of an effect: what the effect says of itself, how its variables take values and what a pass sets on the device,
 * written down line by line. */
#define COBJMACROS
#include <initguid.h>
#include <windows.h>
#include <d3d10_1.h>
#include <d3d10effect.h>
#include "measured_lines.h"
#ifndef SHOW_LINES
#include "d3d10_effect_answers.inc"
#endif

#define CALL(object, method, ...) (object)->lpVtbl->method(object, ##__VA_ARGS__)
#define LENGTH(array) ((int)(sizeof (array) / sizeof *(array)))

#ifdef SHOW_LINES
/* Where a library went wrong, for its listing. */
static LONG WINAPI fallen(EXCEPTION_POINTERS *what)
{
	const ULONG_PTR *stack = (const ULONG_PTR *)
#ifdef _WIN64
		what->ContextRecord->Rsp;
#else
		what->ContextRecord->Esp;
#endif
	const BYTE *const library = (const BYTE *)GetModuleHandleA("d3d10.dll");
	if (what->ExceptionRecord->ExceptionCode != 0xc0000005)
		return EXCEPTION_CONTINUE_SEARCH;
	note("\nfell at %x of", (int)((const BYTE *)what->ExceptionRecord->ExceptionAddress - library));
	for (int index = 0; index < 400; ++index)
		if ((const BYTE *)stack[index] > library && (const BYTE *)stack[index] < library + 0x40000)
			note(" %x", (int)((const BYTE *)stack[index] - library));
	note("\n");
	ExitProcess(99);
}
#endif

static const char source[] =
	"struct Inner { float2 a; float3 b[2]; };\n"
	"cbuffer Shared { float4x4 World : WORLD <string Ui = \"matrix\"; int Order = 3;>; float4 Tint = {0.25, 0.5, 0.75, 1}; float Levels[3] = {1, 2, 3}; };\n"
	"cbuffer Numbers : register(b3) { int Count = -4; uint Size = 7; bool On = true; int3 Spot = {1, 2, 3}; row_major float2x3 Small; float3x2 Wide;\n"
	"	Inner Nested; bool4 Flags = {true, false, true, false}; float4 Many[2]; };\n"
	"cbuffer Packed { float2 Pair : packoffset(c2.y); float4 Front : packoffset(c0); };\n"
	"tbuffer Table : register(t4) { float4 Entries[4]; };\n"
	"float Loose = 9; cbuffer More { float2x3 Turns[2]; row_major float2x4 Flat[2]; int2x2 Steps; float Beside = 7; };\n"
	"SamplerState EmptySampler {}; BlendState EmptyBlend {}; DepthStencilState EmptyDepth {}; RasterizerState EmptyLines {};\n"
	"Texture2D Picture : register(t0) <string File = \"a.dds\";>; Texture2D Pictures[2] : register(t1); TextureCube Sky; Buffer<float4> Values;\n"
	"string Title = \"the title\"; string Names[2] = {\"one\", \"two\"};\n"
	"RenderTargetView Target; DepthStencilView Depth;\n"
	"SamplerState Linear { Filter = MIN_MAG_MIP_LINEAR; AddressU = CLAMP; AddressV = MIRROR; MaxLOD = 5; BorderColor = float4(1, 2, 3, 4); };\n"
	"SamplerComparisonState Compared { Filter = COMPARISON_MIN_MAG_MIP_POINT; ComparisonFunc = LESS; };\n"
	"SamplerState Samplers[2] { { Filter = ANISOTROPIC; MaxAnisotropy = 7; }, { Filter = MIN_MAG_MIP_POINT; } };\n"
	"BlendState Blend { BlendEnable[0] = TRUE; BlendEnable[2] = TRUE; SrcBlend = SRC_ALPHA; DestBlend = INV_SRC_ALPHA; RenderTargetWriteMask[1] = 3; };\n"
	"BlendState NoBlend { BlendEnable[0] = FALSE; };\n"
	"DepthStencilState DepthOff { DepthEnable = FALSE; StencilEnable = TRUE; StencilReadMask = 0x0f; FrontFaceStencilFail = INCR; };\n"
	"RasterizerState Lines { FillMode = WIREFRAME; CullMode = NONE; DepthBias = 4; SlopeScaledDepthBias = 1.5; };\n"
	"struct Vertex { float4 place : SV_Position; float2 at : TEXCOORD0; };\n"
	"Vertex Move(float4 place : POSITION, float2 at : TEXCOORD0, uniform float by) { Vertex o; o.place = mul(place, World) * by + Nested.b[1].xyzz + Levels[1]; o.at = at * Loose; return o; }\n"
	"float4 Paint(Vertex i) : SV_Target { return Picture.Sample(Linear, i.at) * Tint + Pictures[1].Sample(Samplers[1], i.at) + Entries[2] + Count + Pair.x + Sky.Sample(Linear, i.at.xyy); }\n"
	"float4 Plain() : SV_Target { return 1; }\n"
	"[maxvertexcount(3)] void Spread(triangle Vertex i[3], inout TriangleStream<Vertex> o) { o.Append(i[0]); o.Append(i[1]); o.Append(i[2]); }\n"
	"VertexShader Mover = CompileShader(vs_4_0, Move(2)); PixelShader Painters[2] = {CompileShader(ps_4_0, Paint()), CompileShader(ps_4_0, Plain())};\n"
	"GeometryShader Streamed = ConstructGSWithSO(CompileShader(gs_4_0, Spread()), \"SV_Position.xyzw; TEXCOORD0.xy\");\n"
	"technique10 First <int Rank = 2; float3 Where = {1, 2, 3};> {\n"
	"	pass Both <string Note = \"both\";> { SetVertexShader(Mover); SetGeometryShader(NULL); SetPixelShader(Painters[0]); SetBlendState(Blend, float4(1, 2, 3, 4), 0xf0f0);\n"
	"		SetDepthStencilState(DepthOff, 5); SetRasterizerState(Lines); }\n"
	"	pass Inline { SetVertexShader(CompileShader(vs_4_0, Move(3))); SetGeometryShader(Streamed); SetPixelShader(Painters[1]); }\n"
	"	pass Bare { }\n"
	"}\n"
	"technique10 Second { pass { SetPixelShader(NULL); SetRenderTargets(Target, Depth); } }\n";

static ID3D10Device *device;

static void show_type(ID3D10EffectType *type)
{
	D3D10_EFFECT_TYPE_DESC desc = {0};
	const HRESULT result = CALL(type, GetDesc, &desc);
	note(" type %d %x", CALL(type, IsValid), result);
	if (FAILED(result))
		return;
	note(" %s class %d type %d elements %d members %d %dx%d packed %d unpacked %d stride %d", desc.TypeName ? desc.TypeName : "(null)", desc.Class, desc.Type,
		desc.Elements, desc.Members, desc.Rows, desc.Columns, desc.PackedSize, desc.UnpackedSize, desc.Stride);
	for (UINT index = 0; index < desc.Members; ++index) {
		const char *const semantic = CALL(type, GetMemberSemantic, index);
		note(" [%s:%s", CALL(type, GetMemberName, index), semantic ? semantic : "(null)");
		show_type(CALL(type, GetMemberTypeByIndex, index));
		note("]");
	}
}

static void show_variable(ID3D10EffectVariable *variable, BOOL annotations)
{
	D3D10_EFFECT_VARIABLE_DESC desc = {0};
	const HRESULT result = CALL(variable, GetDesc, &desc);
	note(" %d %x", CALL(variable, IsValid), result);
	if (FAILED(result))
		return;
	note(" %s:%s flags %x annotations %d offset %d bind %d", desc.Name ? desc.Name : "(null)", desc.Semantic ? desc.Semantic : "(null)", desc.Flags, desc.Annotations,
		desc.BufferOffset, desc.ExplicitBindPoint);
	show_type(CALL(variable, GetType));
	note(" as %d%d%d%d%d%d%d%d%d%d%d%d%d", CALL(CALL(variable, AsScalar), IsValid), CALL(CALL(variable, AsVector), IsValid), CALL(CALL(variable, AsMatrix), IsValid),
		CALL(CALL(variable, AsString), IsValid), CALL(CALL(variable, AsShaderResource), IsValid), CALL(CALL(variable, AsRenderTargetView), IsValid),
		CALL(CALL(variable, AsDepthStencilView), IsValid), CALL(CALL(variable, AsConstantBuffer), IsValid), CALL(CALL(variable, AsShader), IsValid),
		CALL(CALL(variable, AsBlend), IsValid), CALL(CALL(variable, AsDepthStencil), IsValid), CALL(CALL(variable, AsRasterizer), IsValid),
		CALL(CALL(variable, AsSampler), IsValid));
	D3D10_EFFECT_VARIABLE_DESC parent = {0};
	ID3D10EffectConstantBuffer *const buffer = CALL(variable, GetParentConstantBuffer);
	if (CALL(buffer, GetDesc, &parent) == S_OK)
		note(" in %s", parent.Name);
	for (UINT index = 0; annotations && index < desc.Annotations; ++index) {
		note(" <");
		show_variable(CALL(variable, GetAnnotationByIndex, index), FALSE);
		note(">");
	}
	if (desc.Name && annotations) {
		ID3D10EffectVariable *const element = CALL(variable, GetElement, 1);
		if (CALL(element, IsValid) && CALL(element, GetDesc, &desc) == S_OK) {
			note(" [1] %s offset %d", desc.Name, desc.BufferOffset);
			show_type(CALL(element, GetType));
		}
	}
}

static void describe(ID3D10Effect *effect)
{
	D3D10_EFFECT_DESC desc = {0};
	HRESULT result = CALL(effect, GetDesc, &desc);
	note("effect: valid %d pool %d %x child %d buffers %d shared %d variables %d shared %d techniques %d optimized %d\n", CALL(effect, IsValid), CALL(effect, IsPool), result,
		desc.IsChildEffect, desc.ConstantBuffers, desc.SharedConstantBuffers, desc.GlobalVariables, desc.SharedGlobalVariables, desc.Techniques, CALL(effect, IsOptimized));
	for (UINT index = 0; index < desc.ConstantBuffers + 1; ++index) {
		note("buffer %d:", index);
		show_variable((ID3D10EffectVariable *)CALL(effect, GetConstantBufferByIndex, index), TRUE);
		note("\n");
	}
	for (UINT index = 0; index < desc.GlobalVariables + 1; ++index) {
		note("variable %d:", index);
		show_variable(CALL(effect, GetVariableByIndex, index), TRUE);
		note("\n");
	}
	note("names: %d %d %d %d %d %d\n", CALL(CALL(effect, GetVariableByName, "Tint"), IsValid), CALL(CALL(effect, GetVariableByName, "tint"), IsValid),
		CALL(CALL(effect, GetVariableByName, "Shared"), IsValid), CALL(CALL(effect, GetVariableBySemantic, "WORLD"), IsValid),
		CALL(CALL(effect, GetVariableBySemantic, "world"), IsValid), CALL(CALL(effect, GetConstantBufferByName, "Numbers"), IsValid));
	for (UINT index = 0; index < desc.Techniques + 1; ++index) {
		D3D10_TECHNIQUE_DESC own = {0};
		ID3D10EffectTechnique *const technique = CALL(effect, GetTechniqueByIndex, index);
		result = CALL(technique, GetDesc, &own);
		note("technique %d: %d %x %s passes %d annotations %d", index, CALL(technique, IsValid), result, own.Name ? own.Name : "(null)", own.Passes, own.Annotations);
		for (UINT which = 0; which < own.Annotations; ++which)
			show_variable(CALL(technique, GetAnnotationByIndex, which), FALSE);
		note("\n");
		for (UINT which = 0; which < own.Passes + 1; ++which) {
			D3D10_PASS_DESC part = {0};
			D3D10_PASS_SHADER_DESC shader;
			ID3D10EffectPass *const pass = CALL(technique, GetPassByIndex, which);
			result = CALL(pass, GetDesc, &part);
			note(" pass %d: %d %x %s annotations %d signature %d %d ref %d mask %x factor %d,%d", which, CALL(pass, IsValid), result, part.Name ? part.Name : "(null)",
				part.Annotations, part.pIAInputSignature != NULL, (int)part.IAInputSignatureSize, part.StencilRef, part.SampleMask, (int)(part.BlendFactor[0] * 10),
				(int)(part.BlendFactor[3] * 10));
			for (int stage = 0; stage < 3; ++stage) {
				D3D10_EFFECT_VARIABLE_DESC named = {0};
				D3D10_EFFECT_SHADER_DESC code = {0};
				ZeroMemory(&shader, sizeof shader);
				result = stage == 0 ? CALL(pass, GetVertexShaderDesc, &shader) : stage == 1 ? CALL(pass, GetGeometryShaderDesc, &shader) : CALL(pass, GetPixelShaderDesc, &shader);
				note(" | %x index %d", result, shader.ShaderIndex);
				if (FAILED(result) || !shader.pShaderVariable)
					continue;
				result = CALL(shader.pShaderVariable, GetDesc, &named);
				note(" valid %d %x %s", CALL(shader.pShaderVariable, IsValid), result, named.Name ? named.Name : "(null)");
				result = CALL(shader.pShaderVariable, GetShaderDesc, shader.ShaderIndex, &code);
				note(" %x inline %d code %d signature %d out %s in %d out %d", result, code.IsInline, code.pBytecode != NULL && code.BytecodeLength > 0, code.pInputSignature != NULL,
					code.SODecl ? code.SODecl : "(null)", code.NumInputSignatureEntries, code.NumOutputSignatureEntries);
				for (UINT entry = 0; SUCCEEDED(result) && entry < code.NumInputSignatureEntries + 1; ++entry) {
					D3D10_SIGNATURE_PARAMETER_DESC parameter = {0};
					result = CALL(shader.pShaderVariable, GetInputSignatureElementDesc, shader.ShaderIndex, entry, &parameter);
					note(" (%x %s %d %d %d %x %x)", result, parameter.SemanticName ? parameter.SemanticName : "(null)", parameter.SemanticIndex, parameter.Register,
						parameter.ComponentType, parameter.Mask, parameter.ReadWriteMask);
				}
			}
			note("\n");
		}
	}
	note("by name: %d %d %d\n", CALL(CALL(effect, GetTechniqueByName, "Second"), IsValid), CALL(CALL(effect, GetTechniqueByName, "second"), IsValid),
		CALL(CALL(CALL(effect, GetTechniqueByName, "First"), GetPassByName, "Inline"), IsValid));
}

static void floats(const float *values, int count)
{
	for (int index = 0; index < count; ++index)
		note(" %d", ((const UINT *)values)[index] == 0xdddddddd ? 0 : (int)(values[index] * 100));
}

static void words(const void *bytes, int count)
{
	for (int index = 0; index < count; ++index)
		note(" %x", ((const UINT *)bytes)[index]);
}

static void set_values(ID3D10Effect *effect)
{
	float read[32] = {0};
	int whole[16] = {0};
	BOOL truth[8] = {0};
#define NAMED(name) CALL(effect, GetVariableByName, name)
	ID3D10EffectScalarVariable *const loose = CALL(NAMED("Loose"), AsScalar), *const count = CALL(NAMED("Count"), AsScalar), *const on = CALL(NAMED("On"), AsScalar),
		*const levels = CALL(NAMED("Levels"), AsScalar), *const size = CALL(NAMED("Size"), AsScalar);
	HRESULT result = CALL(loose, GetFloat, read);
	note("scalars: %x %d", result, (int)(read[0] * 100));
	result = CALL(loose, GetInt, whole);
	note(" %x %d", result, whole[0]);
	result = CALL(loose, GetBool, truth);
	note(" %x %d", result, truth[0]);
	result = CALL(count, GetFloat, read);
	note(" %x %d", result, (int)(read[0] * 100));
	result = CALL(count, SetFloat, 2.75f);
	note(" set %x", result);
	CALL(count, GetInt, whole);
	note(" %d", whole[0]);
	CALL(size, SetFloat, -2.75f);
	CALL(size, GetInt, whole);
	note(" %d", whole[0]);
	result = CALL(on, SetInt, 7);
	CALL(on, GetInt, whole);
	note(" %x %d", result, whole[0]);
	CALL(on, GetRawValue, whole, 0, 4);
	note(" raw %x", whole[0]);
	CALL(on, GetFloat, read);
	note(" %d", (int)(read[0] * 100));
	CALL(loose, SetBool, 5);
	CALL(loose, GetFloat, read);
	note(" %d", (int)(read[0] * 100));
	result = CALL(levels, GetFloatArray, read, 0, 3);
	note(" array %x", result);
	floats(read, 3);
	result = CALL(levels, SetFloatArray, (float[]){5, 6}, 1, 2);
	CALL(levels, GetFloatArray, read, 0, 3);
	note(" %x", result);
	floats(read, 3);
	result = CALL(levels, SetFloatArray, (float[]){6, 7}, 1, 2);
	note(" again %x", result);
	result = CALL(levels, SetFloat, 8.0f);
	note(" one %x", result);
	CALL(levels, GetIntArray, whole, 0, 3);
	words(whole, 3);
	ID3D10EffectScalarVariable *const second = CALL(CALL(levels, GetElement, 1), AsScalar);
	result = CALL(second, SetFloat, 4.5f);
	CALL(levels, GetFloatArray, read, 0, 3);
	note(" element %x", result);
	floats(read, 3);
	ID3D10EffectScalarVariable *const wrong = CALL(NAMED("Tint"), AsScalar);
	note(" wrong %x %d\n", CALL(wrong, SetFloat, 1), CALL(CALL(wrong, GetType), IsValid));

	ID3D10EffectVectorVariable *const tint = CALL(NAMED("Tint"), AsVector), *const spot = CALL(NAMED("Spot"), AsVector), *const flags = CALL(NAMED("Flags"), AsVector),
		*const many = CALL(NAMED("Many"), AsVector);
	result = CALL(tint, GetFloatVector, read);
	note("vectors: %x", result);
	floats(read, 4);
	result = CALL(tint, SetFloatVector, (float[]){1, 2, 3, 4});
	CALL(tint, GetIntVector, whole);
	note(" %x", result);
	words(whole, 4);
	result = CALL(spot, SetFloatVector, (float[]){1.5f, -2.5f, 3, 4});
	CALL(spot, GetIntVector, whole);
	note(" %x", result);
	words(whole, 3);
	result = CALL(flags, GetBoolVector, truth);
	note(" %x", result);
	words(truth, 4);
	result = CALL(flags, SetIntVector, (int[]){0, 3, 0, -1});
	CALL(flags, GetFloatVector, read);
	note(" %x", result);
	floats(read, 4);
	CALL(flags, GetRawValue, whole, 0, 16);
	words(whole, 4);
	result = CALL(many, SetFloatVectorArray, (float[]){1, 2, 3, 4, 5, 6, 7, 8}, 0, 2);
	note(" %x", result);
	result = CALL(many, GetFloatVectorArray, read, 1, 1);
	note(" %x", result);
	floats(read, 4);
	result = CALL(many, SetRawValue, (float[]){9, 8}, 16, 8);
	CALL(many, GetFloatVectorArray, read, 0, 2);
	note(" raw %x", result);
	floats(read, 8);
	result = CALL(many, GetRawValue, read, 24, 16);
	note(" beyond %x\n", result);

	ID3D10EffectMatrixVariable *const world = CALL(NAMED("World"), AsMatrix), *const small = CALL(NAMED("Small"), AsMatrix), *const wide = CALL(NAMED("Wide"), AsMatrix);
	float matrix[16];
	for (int index = 0; index < 16; ++index)
		matrix[index] = (float)index + 1;
	ID3D10EffectMatrixVariable *const all[] = {world, small, wide};
	for (int index = 0; index < 3; ++index) {
		static const char *const names[] = {"World", "Small", "Wide"};
		static const int counts[] = {16, 7, 7};
		result = CALL(all[index], SetMatrix, matrix);
		note("%s %x raw", names[index], result);
		result = CALL(all[index], GetRawValue, read, 0, counts[index] * 4);
		note(" %x", result);
		floats(read, counts[index]);
		ZeroMemory(read, sizeof read);
		result = CALL(all[index], GetMatrix, read);
		note(" | %x", result);
		floats(read, 16);
		result = CALL(all[index], GetMatrixTranspose, read);
		note(" | %x", result);
		floats(read, 16);
		CALL(all[index], SetMatrixTranspose, matrix);
		CALL(all[index], GetRawValue, read, 0, counts[index] * 4);
		note(" | ");
		floats(read, counts[index]);
		note("\n");
	}
	CALL(world, SetMatrix, matrix);
	const char *text = NULL, *both[2] = {NULL};
	result = CALL(CALL(NAMED("Title"), AsString), GetString, &text);
	note("strings: %x %s", result, text ? text : "(null)");
	result = CALL(CALL(NAMED("Names"), AsString), GetStringArray, both, 0, 2);
	note(" %x %s %s", result, both[0] ? both[0] : "(null)", both[1] ? both[1] : "(null)");
	result = CALL(CALL(CALL(NAMED("Picture"), GetAnnotationByName, "File"), AsString), GetString, &text);
	note(" %x %s", result, text ? text : "(null)");
	result = CALL(CALL(CALL(NAMED("World"), GetAnnotationByName, "Order"), AsScalar), GetInt, whole);
	note(" %x %d", result, whole[0]);
	result = CALL(CALL(CALL(NAMED("World"), GetAnnotationByName, "Order"), AsScalar), SetInt, 5);
	note(" %x\n", result);
	ID3D10EffectVariable *const nested = NAMED("Nested");
	note("members:");
	show_variable(CALL(nested, GetMemberByName, "b"), TRUE);
	note(" |");
	show_variable(CALL(CALL(nested, GetMemberByIndex, 1), GetElement, 1), FALSE);
	note(" | %d %d\n", CALL(CALL(nested, GetMemberByIndex, 2), IsValid), CALL(CALL(nested, GetMemberBySemantic, "a"), IsValid));
}

/* What the places given to arrays of values do. */
static void show_arrays(ID3D10Effect *effect)
{
	float read[48];
	int whole[8] = {0};
	ID3D10EffectScalarVariable *const levels = CALL(NAMED("Levels"), AsScalar);
	ID3D10EffectVectorVariable *const many = CALL(NAMED("Many"), AsVector), *const pairs = CALL(CALL(NAMED("Nested"), GetMemberByName, "b"), AsVector);
	ID3D10EffectVectorVariable *const flags = CALL(NAMED("Flags"), AsVector);
	ID3D10EffectMatrixVariable *const turns = CALL(NAMED("Turns"), AsMatrix), *const flat = CALL(NAMED("Flat"), AsMatrix), *const steps = CALL(NAMED("Steps"), AsMatrix);
	ID3D10EffectMatrixVariable *const matrices[] = {turns, flat, steps};
	float values[48];
	for (int index = 0; index < 48; ++index)
		values[index] = (float)index + 1;
	CALL(levels, SetFloatArray, values, 0, 3);
	HRESULT result = CALL(levels, GetFloatArray, read, 1, 2);
	note("arrays: scalars %x", result);
	floats(read, 2);
	result = CALL(levels, GetIntArray, whole, 2, 1);
	note(" %x %d", result, whole[0]);
	result = CALL(CALL(CALL(levels, GetElement, 2), AsScalar), GetFloat, read);
	note(" %x", result);
	floats(read, 1);
	CALL(many, SetFloatVectorArray, values, 0, 2);
	result = CALL(many, SetFloatVectorArray, values + 3, 0, 1);
	CALL(many, GetFloatVectorArray, read, 0, 2);
	note(" vectors %x", result);
	floats(read, 8);
	result = CALL(many, GetFloatVectorArray, read, 1, 1);
	note(" %x", result);
	floats(read, 4);
	result = CALL(pairs, SetFloatVectorArray, values, 0, 2);
	CALL(pairs, GetRawValue, read, 0, 28);
	note(" threes %x", result);
	floats(read, 7);
	ZeroMemory(read, sizeof read);
	CALL(pairs, GetFloatVectorArray, read, 0, 2);
	note(" read");
	floats(read, 8);
	CALL(flags, SetRawValue, (int[]){1, 0, 5, -1}, 0, 16);
	CALL(flags, GetFloatVector, read);
	floats(read, 4);
	CALL(flags, GetIntVector, whole);
	words(whole, 4);
	CALL(flags, GetBoolVector, whole);
	words(whole, 4);
	for (int index = 0; index < 3; ++index) {
		static const BYTE sizes[] = {60, 64, 28};
		note("\nmatrices %d", index);
		result = CALL(matrices[index], SetMatrixArray, values, 0, index == 2 ? 1 : 2);
		note(" %x", result);
		CALL(matrices[index], GetRawValue, read, 0, sizes[index]);
		floats(read, sizes[index] / 4);
		result = CALL(matrices[index], SetMatrixArray, values + 7, index != 2, 1);
		CALL(matrices[index], GetRawValue, read, 0, sizes[index]);
		note(" | %x", result);
		floats(read, sizes[index] / 4);
		ZeroMemory(read, sizeof read);
		result = CALL(matrices[index], GetMatrixArray, read, 0, index == 2 ? 1 : 2);
		note(" | %x", result);
		floats(read, 32);
		ZeroMemory(read, sizeof read);
		result = CALL(matrices[index], GetMatrixTransposeArray, read, index != 2, 1);
		note(" | %x", result);
		floats(read, 16);
	}
	note("\n");
}

static void show_states(ID3D10Effect *effect)
{
	D3D10_SAMPLER_DESC sampler;
	D3D10_BLEND_DESC blend;
	D3D10_DEPTH_STENCIL_DESC depth;
	D3D10_RASTERIZER_DESC raster;
	static const char *const samplers[] = {"Linear", "Compared", "Samplers"};
	for (int index = 0; index < 3; ++index) {
		ID3D10EffectSamplerVariable *const own = CALL(NAMED(samplers[index]), AsSampler);
		for (UINT which = 0; which < (index == 2 ? 2 : 1); ++which) {
			ID3D10SamplerState *state = NULL;
			ZeroMemory(&sampler, sizeof sampler);
			HRESULT result = CALL(own, GetBackingStore, which, &sampler);
			note("%s %d: %x", samplers[index], which, result);
			words(&sampler, sizeof sampler / 4);
			result = CALL(own, GetSampler, which, &state);
			note(" | %x %d\n", result, state != NULL);
			if (state)
				CALL(state, Release);
		}
	}
	HRESULT result = CALL(CALL(NAMED("Blend"), AsBlend), GetBackingStore, 0, &blend);
	note("Blend: %x", result);
	words(&blend, sizeof blend / 4);
	result = CALL(CALL(NAMED("NoBlend"), AsBlend), GetBackingStore, 0, &blend);
	note("\nNoBlend: %x", result);
	words(&blend, sizeof blend / 4);
	result = CALL(CALL(NAMED("DepthOff"), AsDepthStencil), GetBackingStore, 0, &depth);
	note("\nDepthOff: %x", result);
	words(&depth, sizeof depth / 4);
	result = CALL(CALL(NAMED("Lines"), AsRasterizer), GetBackingStore, 0, &raster);
	note("\nLines: %x", result);
	words(&raster, sizeof raster / 4);
	CALL(CALL(NAMED("EmptySampler"), AsSampler), GetBackingStore, 0, &sampler);
	note("\nempty:");
	words(&sampler, sizeof sampler / 4);
	CALL(CALL(NAMED("EmptyBlend"), AsBlend), GetBackingStore, 0, &blend);
	note(" |");
	words(&blend, sizeof blend / 4);
	CALL(CALL(NAMED("EmptyDepth"), AsDepthStencil), GetBackingStore, 0, &depth);
	note(" |");
	words(&depth, sizeof depth / 4);
	CALL(CALL(NAMED("EmptyLines"), AsRasterizer), GetBackingStore, 0, &raster);
	note(" |");
	words(&raster, sizeof raster / 4);
	note("\n");
}

/* What the device holds, seen from a pass's work. */
static void show_device(void)
{
	ID3D10VertexShader *vertex = NULL;
	ID3D10GeometryShader *geometry = NULL;
	ID3D10PixelShader *pixel = NULL;
	ID3D10BlendState *blend = NULL;
	ID3D10DepthStencilState *depth = NULL;
	ID3D10RasterizerState *raster = NULL;
	ID3D10Buffer *buffers[2][6] = {{NULL}};
	ID3D10SamplerState *samplers[4] = {NULL};
	ID3D10ShaderResourceView *views[6] = {NULL};
	float factor[4] = {0};
	UINT mask = 0, reference = 0;
	CALL(device, VSGetShader, &vertex);
	CALL(device, GSGetShader, &geometry);
	CALL(device, PSGetShader, &pixel);
	CALL(device, OMGetBlendState, &blend, factor, &mask);
	CALL(device, OMGetDepthStencilState, &depth, &reference);
	CALL(device, RSGetState, &raster);
	CALL(device, VSGetConstantBuffers, 0, 6, buffers[0]);
	CALL(device, PSGetConstantBuffers, 0, 6, buffers[1]);
	CALL(device, PSGetSamplers, 0, 4, samplers);
	CALL(device, PSGetShaderResources, 0, 6, views);
	note(" shaders %d%d%d states %d%d%d factor %d mask %x ref %d", vertex != NULL, geometry != NULL, pixel != NULL, blend != NULL, depth != NULL, raster != NULL,
		(int)factor[1], mask, reference);
	for (int stage = 0; stage < 2; ++stage)
		for (int slot = 0; slot < 6; ++slot) {
			D3D10_BUFFER_DESC desc;
			if (!buffers[stage][slot])
				continue;
			CALL(buffers[stage][slot], GetDesc, &desc);
			note(" %cb%d size %d usage %d bind %x cpu %x", stage ? 'p' : 'v', slot, desc.ByteWidth, desc.Usage, desc.BindFlags, desc.CPUAccessFlags);
			desc.Usage = D3D10_USAGE_STAGING;
			desc.BindFlags = 0;
			desc.CPUAccessFlags = D3D10_CPU_ACCESS_READ;
			ID3D10Buffer *copy = NULL;
			void *data = NULL;
			CALL(device, CreateBuffer, &desc, NULL, &copy);
			CALL(device, CopyResource, (ID3D10Resource *)copy, (ID3D10Resource *)buffers[stage][slot]);
			if (CALL(copy, Map, D3D10_MAP_READ, 0, &data) == S_OK) {
				/* Windows leaves a mark where no variable lies. */
				for (UINT index = 0; index < desc.ByteWidth / 4; ++index)
					note(" %x", ((const UINT *)data)[index] == 0xdddddddd ? 0 : ((const UINT *)data)[index]);
			}
			CALL(copy, Release);
			CALL(buffers[stage][slot], Release);
		}
	note(" samplers %d%d%d%d views", samplers[0] != NULL, samplers[1] != NULL, samplers[2] != NULL, samplers[3] != NULL);
	for (int slot = 0; slot < 6; ++slot)
		if (views[slot]) {
			D3D10_SHADER_RESOURCE_VIEW_DESC desc;
			CALL(views[slot], GetDesc, &desc);
			note(" %d:%d.%d", slot, desc.ViewDimension, desc.Format);
			CALL(views[slot], Release);
		} else
			note(" %d:none", slot);
	note("\n");
	for (int slot = 0; slot < 4; ++slot)
		if (samplers[slot])
			CALL(samplers[slot], Release);
	if (vertex)
		CALL(vertex, Release);
	if (geometry)
		CALL(geometry, Release);
	if (pixel)
		CALL(pixel, Release);
	if (blend)
		CALL(blend, Release);
	if (depth)
		CALL(depth, Release);
	if (raster)
		CALL(raster, Release);
}

static void show_mask(const D3D10_STATE_BLOCK_MASK *mask)
{
	const BYTE *const bytes = (const BYTE *)mask;
	for (int index = 0; index < (int)sizeof *mask; ++index)
		if (bytes[index])
			note(" %d:%x", index, bytes[index]);
}

static void apply(ID3D10Effect *effect)
{
	const D3D10_TEXTURE2D_DESC shape = {4, 4, 1, 1, DXGI_FORMAT_R8G8B8A8_UNORM, {1, 0}, D3D10_USAGE_DEFAULT, 0x28, 0, 0};
	ID3D10Texture2D *texture = NULL;
	ID3D10ShaderResourceView *view = NULL, *read[2] = {NULL};
	ID3D10RenderTargetView *target = NULL, *read_target = NULL;
	CALL(device, CreateTexture2D, &shape, NULL, &texture);
	CALL(device, CreateShaderResourceView, (ID3D10Resource *)texture, NULL, &view);
	CALL(device, CreateRenderTargetView, (ID3D10Resource *)texture, NULL, &target);
	ID3D10EffectShaderResourceVariable *const picture = CALL(NAMED("Picture"), AsShaderResource), *const pictures = CALL(NAMED("Pictures"), AsShaderResource);
	HRESULT result = CALL(picture, SetResource, view);
	note("views: %x", result);
	result = CALL(picture, GetResource, &read[0]);
	note(" %x %d", result, read[0] == view);
	result = CALL(pictures, SetResourceArray, (ID3D10ShaderResourceView *[]){view, view}, 0, 2);
	note(" %x", result);
	result = CALL(pictures, SetResourceArray, (ID3D10ShaderResourceView *[]){view, view}, 1, 1);
	note(" %x", result);
	result = CALL(pictures, GetResourceArray, read, 0, 2);
	note(" %x %d", result, read[1] == view);
	result = CALL(CALL(NAMED("Target"), AsRenderTargetView), SetRenderTarget, target);
	note(" %x", result);
	result = CALL(CALL(NAMED("Target"), AsRenderTargetView), GetRenderTarget, &read_target);
	note(" %x %d\n", result, read_target == target);
	ID3D10EffectTechnique *const first = CALL(effect, GetTechniqueByIndex, 0), *const second = CALL(effect, GetTechniqueByIndex, 1);
	for (UINT index = 0; index < 4; ++index) {
		D3D10_STATE_BLOCK_MASK mask;
		ID3D10EffectPass *const pass = index < 3 ? CALL(first, GetPassByIndex, index) : CALL(second, GetPassByIndex, 0);
		ZeroMemory(&mask, sizeof mask);
		result = CALL(pass, ComputeStateBlockMask, &mask);
		note("mask %x", result);
		show_mask(&mask);
		result = CALL(pass, Apply, 0);
		note("\napply %d: %x", index, result);
		show_device();
	}
	CALL(CALL(NAMED("Tint"), AsVector), SetFloatVector, (float[]){7, 7, 7, 7});
	result = CALL(CALL(first, GetPassByIndex, 0), Apply, 0);
	note("again: %x", result);
	show_device();
	ID3D10Buffer *own = NULL, *given = NULL;
	ID3D10EffectConstantBuffer *const shared = CALL(effect, GetConstantBufferByName, "Shared");
	result = CALL(shared, GetConstantBuffer, &own);
	note("buffer: %x %d", result, own != NULL);
	const D3D10_BUFFER_DESC desc = {256, D3D10_USAGE_DEFAULT, D3D10_BIND_CONSTANT_BUFFER, 0, 0};
	CALL(device, CreateBuffer, &desc, NULL, &given);
	result = CALL(shared, SetConstantBuffer, given);
	note(" set %x", result);
	CALL(CALL(first, GetPassByIndex, 0), Apply, 0);
	show_device();
	CALL(shared, SetConstantBuffer, NULL);
	ID3D10VertexShader *vertex = NULL;
	ID3D10PixelShader *pixel = NULL;
	result = CALL(CALL(NAMED("Mover"), AsShader), GetVertexShader, 0, &vertex);
	note("shaders: %x %d", result, vertex != NULL);
	result = CALL(CALL(NAMED("Mover"), AsShader), GetPixelShader, 0, &pixel);
	note(" %x %d", result, pixel != NULL);
	result = CALL(CALL(NAMED("Painters"), AsShader), GetPixelShader, 1, &pixel);
	note(" %x %d", result, pixel != NULL);
	result = CALL(CALL(NAMED("Painters"), AsShader), GetPixelShader, 2, &pixel);
	note(" %x\n", result);
	ID3D10Device *owner = NULL;
	result = CALL(effect, GetDevice, &owner);
	note("device: %x %d", result, owner == device);
	note("\n");
}

static void blocks(void)
{
	D3D10_STATE_BLOCK_MASK first, second, out;
	HRESULT result = D3D10StateBlockMaskEnableAll(&first);
	note("masks: %x", result);
	show_mask(&first);
	result = D3D10StateBlockMaskDisableAll(&second);
	note("\n %x", result);
	show_mask(&second);
	result = D3D10StateBlockMaskEnableCapture(&second, D3D10_DST_PS_SHADER_RESOURCES, 5, 20);
	note(" %x", result);
	show_mask(&second);
	result = D3D10StateBlockMaskDisableCapture(&second, D3D10_DST_PS_SHADER_RESOURCES, 8, 3);
	note(" %x", result);
	show_mask(&second);
	note(" %x %x %x", D3D10StateBlockMaskEnableCapture(&second, D3D10_DST_PS_SHADER_RESOURCES, 100, 40), D3D10StateBlockMaskEnableCapture(&second, 99, 0, 1),
		D3D10StateBlockMaskEnableCapture(NULL, D3D10_DST_VS, 0, 1));
	note(" %d %d %d %d", D3D10StateBlockMaskGetSetting(&second, D3D10_DST_PS_SHADER_RESOURCES, 5), D3D10StateBlockMaskGetSetting(&second, D3D10_DST_PS_SHADER_RESOURCES, 8),
		D3D10StateBlockMaskGetSetting(&second, D3D10_DST_PS_SHADER_RESOURCES, 200), D3D10StateBlockMaskGetSetting(&first, D3D10_DST_RS_VIEWPORTS, 0));
	for (UINT kind = 0; kind < 24; ++kind) {
		D3D10StateBlockMaskDisableAll(&second);
		result = D3D10StateBlockMaskEnableCapture(&second, kind, 0, 1);
		note("\n kind %d %x", kind, result);
		show_mask(&second);
	}
	D3D10StateBlockMaskDisableAll(&second);
	D3D10StateBlockMaskEnableCapture(&second, D3D10_DST_VS_SAMPLERS, 0, 9);
	result = D3D10StateBlockMaskDifference(&first, &second, &out);
	note("\n difference %x", result);
	show_mask(&out);
	result = D3D10StateBlockMaskIntersect(&first, &second, &out);
	note(" intersect %x", result);
	show_mask(&out);
	result = D3D10StateBlockMaskUnion(&second, &second, &out);
	note(" union %x", result);
	show_mask(&out);
	ID3D10StateBlock *block = NULL;
	D3D10StateBlockMaskDisableAll(&second);
	D3D10StateBlockMaskEnableCapture(&second, D3D10_DST_PS, 0, 1);
	D3D10StateBlockMaskEnableCapture(&second, D3D10_DST_OM_BLEND_STATE, 0, 1);
	result = D3D10CreateStateBlock(device, &second, &block);
	note("\nblock %x", result);
	if (!block)
		return;
	note(" capture %x", CALL(block, Capture));
	CALL(device, ClearState);
	show_device();
	note(" apply %x", CALL(block, Apply));
	show_device();
	note(" again %x", CALL(block, Apply));
	show_device();
	note(" release %x\n", CALL(block, ReleaseAllDeviceObjects));
}

/* What a pass sets that depends on the variables. */
static void show_pass(ID3D10Effect *effect, UINT index)
{
	ID3D10BlendState *blend = NULL;
	ID3D10DepthStencilState *depth = NULL;
	float factor[4] = {0};
	UINT mask = 0, reference = 0;
	const HRESULT result = CALL(CALL(CALL(effect, GetTechniqueByIndex, 0), GetPassByIndex, index), Apply, 0);
	CALL(device, OMGetBlendState, &blend, factor, &mask);
	CALL(device, OMGetDepthStencilState, &depth, &reference);
	note(" %x mask %x ref %d", result, mask, reference);
	floats(factor, 4);
	if (blend)
		CALL(blend, Release);
	if (depth)
		CALL(depth, Release);
}

/* The expressions of passes are worked out each time one is applied. */
static void expressions(void)
{
	static const char start[] = "float a = 1; float4 v = {1, 2, 3, 4}; int i = 2; uint u = 3; bool b = true; float4x4 m = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16}; float f[3] = {5, 6, 7}; Texture2D t[3];\n"
		"technique10 T { pass P { SetBlendState(NULL, ";
	static const char *const middles[] = {"v * a", "float4(a + 1, a - i, a / 2, -a)", "float4(sin(a), cos(a), exp2(a), log2(a))",
		"float4(min(a, v.y), max(a, 3), saturate(a), abs(a))", "float4(i + 1, i * 3, i / 2, i % 3)", "float4(u + 1, u / 2, u % 2, u >> 1)",
		"mul(v, m)", "float4(sqrt(a), rsqrt(a), 1 / a, pow(a, 3))", "float4(i & 3, i | 4, i ^ 1, ~i)",
		"float4(atan2(a, 2), asin(a), acos(a), tan(a))", "dot(v, v)", "normalize(v)", "lerp(v, v.yzwx, a)", "float4(i << 2, -i, abs(i), min(i, 5))", "v.x",
		"float4(max(u, 2), u, (float)u, 1)", "float4((int)a, (uint)a, (bool)a, 1)"};
	for (int index = 0; index < LENGTH(middles); ++index) {
		char text[1024];
		ID3D10Blob *code = NULL, *errors = NULL;
		wsprintfA(text, "%s%s, 1); } }\n", start, middles[index]);
		const HRESULT result = D3D10CompileEffectFromMemory(text, lstrlenA(text), "x", NULL, NULL, 0, 0, &code, &errors);
		note("%s: %x", middles[index], result);
		ID3D10Effect *effect = NULL;
		if (SUCCEEDED(result))
			D3D10CreateEffectFromMemory(CALL(code, GetBufferPointer), CALL(code, GetBufferSize), 0, device, NULL, &effect);
		if (effect) {
			show_pass(effect, 0);
			CALL(CALL(CALL(effect, GetVariableByName, "a"), AsScalar), SetFloat, 2.5f);
			CALL(CALL(CALL(effect, GetVariableByName, "i"), AsScalar), SetInt, 1);
			CALL(CALL(CALL(effect, GetVariableByName, "b"), AsScalar), SetBool, FALSE);
			show_pass(effect, 0);
			CALL(effect, Release);
		}
		note("\n");
	}
	static const char index_text[] = "int i = 0; int j = 1; uint u = 1; float w = 3; Texture2D t[3]; SamplerState s[2] { { Filter = MIN_MAG_MIP_POINT; }, { Filter = ANISOTROPIC; MaxAnisotropy = 3; } };\n"
		"float4 P() : SV_Target { return 1; } float4 Q() : SV_Target { return 2; }\n"
		"PixelShader p[2] = {CompileShader(ps_4_0, P()), CompileShader(ps_4_0, Q())};\n"
		"technique10 T { pass A { SetPixelShader(p[i]); } pass B { SetPixelShader(p[i + j]); } pass C { SetPixelShader(p[1]); SetDepthStencilState(NULL, i + 1); } pass D { SetPixelShader(p[u]); SetDepthStencilState(NULL, u * 2); SetBlendState(NULL, float4(1, 2, 3, w), w); SetRasterizerState(NULL); } }\n";
	ID3D10Blob *code = NULL, *errors = NULL;
	const HRESULT result = D3D10CompileEffectFromMemory((void *)index_text, sizeof index_text - 1, "x", NULL, NULL, 0, 0, &code, &errors);
	note("indexed: %x", result);
	ID3D10Effect *effect = NULL;
	if (SUCCEEDED(result))
		D3D10CreateEffectFromMemory(CALL(code, GetBufferPointer), CALL(code, GetBufferSize), 0, device, NULL, &effect);
	for (UINT index = 0; effect && index < 4; ++index) {
		show_pass(effect, index);
		ID3D10PixelShader *shader = NULL;
		D3D10_PASS_SHADER_DESC of = {0};
		CALL(device, PSGetShader, &shader);
		CALL(CALL(CALL(effect, GetTechniqueByIndex, 0), GetPassByIndex, index), GetPixelShaderDesc, &of);
		note(" shader %d index %d |", shader != NULL, of.ShaderIndex);
		if (shader)
			CALL(shader, Release);
	}
	if (effect)
		CALL(effect, Release);
	note("\n");
}

/* What is left of an effect that needs its names no more. */
static void optimized(void)
{
	static const char text[] = "cbuffer Own { float4 Tint = {1, 2, 3, 4}; float2x3 Turned = {1, 2, 3, 4, 5, 6}; row_major float2x3 Straight = {1, 2, 3, 4, 5, 6};\n"
		"	float3 Rows[2] = {1, 2, 3, 4, 5, 6}; bool Yes = true; float2x2 Twice[2] = {1, 2, 3, 4, 5, 6, 7, 8}; }; float4 Paint() : SV_Target { return Tint; }\n"
		"technique10 T { pass P { SetPixelShader(CompileShader(ps_4_0, Paint())); } }\n";
	ID3D10Blob *code = NULL, *errors = NULL;
	ID3D10Effect *effect = NULL;
	HRESULT result = D3D10CompileEffectFromMemory((void *)text, sizeof text - 1, "small", NULL, NULL, 0, 0, &code, &errors);
	if (SUCCEEDED(result))
		result = D3D10CreateEffectFromMemory(CALL(code, GetBufferPointer), CALL(code, GetBufferSize), 0, device, NULL, &effect);
	note("optimize: %x", result);
	if (!effect)
		return;
	ID3D10EffectTechnique *const technique = CALL(effect, GetTechniqueByIndex, 0);
	ID3D10EffectVariable *const tint = CALL(effect, GetVariableByName, "Tint");
	static const char *const filled[] = {"Turned", "Straight", "Rows", "Yes", "Twice"};
	static const BYTE sizes[] = {11, 7, 7, 1, 14};
	for (int index = 0; index < LENGTH(filled); ++index) {
		float read[16] = {0};
		UINT bits;
		CALL(CALL(effect, GetVariableByName, filled[index]), GetRawValue, read, 0, sizes[index] * sizeof(float));
		note(" %s", filled[index]);
		memcpy(&bits, read, sizeof bits);
		if (index == 3)
			note(" %x", bits);
		else
			floats(read, sizes[index]);
	}
	result = CALL(effect, Optimize);
	note(" %x %d", result, CALL(effect, IsOptimized));
	D3D10_EFFECT_VARIABLE_DESC named = {0};
	result = CALL(tint, GetDesc, &named);
	note(" %x %s", result, named.Name ? named.Name : "(null)");
	note(" valid %d %d", CALL(tint, IsValid), CALL(CALL(effect, GetVariableByName, "Tint"), IsValid));
	result = CALL(CALL(technique, GetPassByIndex, 0), Apply, 0);
	note(" %x\n", result);
	CALL(effect, Release);
}

static void pools(void)
{
	static const char parent[] = "shared cbuffer Common { float4 Tone = {1, 2, 3, 4}; }; shared Texture2D Shown; float Unshared;\n";
	static const char child[] = "shared cbuffer Common { float4 Tone; }; shared Texture2D Shown; float Own;\nfloat4 Paint() : SV_Target { return Tone * Own; }\n"
		"technique10 T { pass P { SetPixelShader(CompileShader(ps_4_0, Paint())); } }\n";
	ID3D10Blob *code = NULL, *errors = NULL;
	ID3D10EffectPool *pool = NULL;
	ID3D10Effect *effect = NULL;
	HRESULT result = D3D10CompileEffectFromMemory((void *)parent, sizeof parent - 1, "parent", NULL, NULL, 0, 0, &code, &errors);
	note("pool: %x", result);
	if (FAILED(result))
		return;
	result = D3D10CreateEffectPoolFromMemory(CALL(code, GetBufferPointer), CALL(code, GetBufferSize), 0, device, &pool);
	note(" %x", result);
	if (!pool)
		return;
	ID3D10Effect *const common = CALL(pool, AsEffect);
	note(" valid %d pool %d", CALL(common, IsValid), CALL(common, IsPool));
	result = D3D10CompileEffectFromMemory((void *)child, sizeof child - 1, "child", NULL, NULL, 0, D3D10_EFFECT_COMPILE_CHILD_EFFECT, &code, &errors);
	note(" child %x", result);
	if (FAILED(result)) {
		note("\n");
		return;
	}
	/* A child is made by saying that it is one, with the pool it shares; anything else is made without. */
	static const char whole[] = "float Own; technique10 T { pass P { SetPixelShader(NULL); } }\n";
	ID3D10Blob *plain = NULL;
	result = D3D10CompileEffectFromMemory((void *)whole, sizeof whole - 1, "whole", NULL, NULL, 0, 0, &plain, &errors);
	note(" whole %x", result);
	for (int index = 0; plain && index < 8; ++index) {
		ID3D10Blob *const from = index & 4 ? plain : code;
		result = D3D10CreateEffectFromMemory(CALL(from, GetBufferPointer), CALL(from, GetBufferSize), index & 1 ? D3D10_EFFECT_COMPILE_CHILD_EFFECT : 0, device,
			index & 2 ? pool : NULL, &effect);
		note(" %x", result);
		if (SUCCEEDED(result))
			CALL(effect, Release);
	}
	effect = NULL;
	result = D3D10CreateEffectFromMemory(CALL(code, GetBufferPointer), CALL(code, GetBufferSize), D3D10_EFFECT_COMPILE_CHILD_EFFECT, device, pool, &effect);
	note(" %x\n", result);
	if (effect) {
		float read[4] = {0};
		describe(effect);
		CALL(CALL(CALL(common, GetVariableByName, "Tone"), AsVector), SetFloatVector, (float[]){5, 6, 7, 8});
		CALL(CALL(NAMED("Tone"), AsVector), GetFloatVector, read);
		note("shared value");
		floats(read, 4);
		ID3D10EffectTechnique *const technique = CALL(effect, GetTechniqueByIndex, 0);
		note("\nshared apply %x", CALL(CALL(technique, GetPassByIndex, 0), Apply, 0));
		show_device();
		note("pool left %d", CALL(pool, Release));
		note(" child left %d\n", CALL(effect, Release));
	}
}

#ifdef __i386__
#define ENTRY __attribute__((force_align_arg_pointer))
#else
#define ENTRY
#endif

ENTRY void raven_entry(void)
{
#ifdef SHOW_LINES
	AddVectoredExceptionHandler(1, fallen);
#endif
	ID3D10Blob *code = NULL, *errors = NULL;
	ID3D10Effect *effect = NULL;
#ifdef SHOW_LINES
	/* The same device for either library: that of the newer one of the system. */
	HRESULT (WINAPI *const create)(IDXGIAdapter *, D3D10_DRIVER_TYPE, HMODULE, UINT, UINT, UINT, ID3D10Device **) =
		(void *)GetProcAddress(LoadLibraryA("d3d10_1.dll"), "D3D10CreateDevice1");
	HRESULT result = create(NULL, D3D10_DRIVER_TYPE_WARP, NULL, 0, 0xa000, 0x20, &device);
#else
	HRESULT result = D3D10CreateDevice(NULL, D3D10_DRIVER_TYPE_HARDWARE, NULL, 0, D3D10_SDK_VERSION, &device);
#endif
#ifndef SHOW_LINES
	measured_sums = answers;
	measured_count = LENGTH(answers);
#endif
	note("device %x\n", result);
	result = D3D10CompileEffectFromMemory((void *)source, sizeof source - 1, "effect", NULL, NULL, 0, 0, &code, &errors);
	note("compiled %x\n", result);
	if (errors)
		note("%s\n", CALL(errors, GetBufferPointer));
	if (code) {
		result = D3D10CreateEffectFromMemory((void *)source, sizeof source - 1, 0, device, NULL, &effect);
		note("from text %x", result);
		result = D3D10CreateEffectFromMemory(CALL(code, GetBufferPointer), 40, 0, device, NULL, &effect);
		note(" cut %x", result);
		result = D3D10CreateEffectFromMemory(CALL(code, GetBufferPointer), CALL(code, GetBufferSize), 0, device, NULL, &effect);
		note(" effect %x\n", result);
	}
	if (effect) {
		void (*const parts[])(ID3D10Effect *) = {describe, set_values, show_arrays, show_states, apply};
		for (int index = 0; index < LENGTH(parts); ++index)
			parts[index](effect);
	}
	blocks();
	if (effect)
		note("left %d\n", CALL(effect, Release));
	optimized();
	pools();
	note("profiles %s %s %s\n", D3D10GetVertexShaderProfile(device), D3D10GetGeometryShaderProfile(device), D3D10GetPixelShaderProfile(device));
	expressions();
	measured_end();
}
