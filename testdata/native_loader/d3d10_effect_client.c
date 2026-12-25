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
