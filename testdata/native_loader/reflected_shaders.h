/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Small shaders of every kind, whose descriptions are asked for: compiled where the test runs, and as Windows compiled them. */
#pragma once

static const struct {
	const char *name, *target, *source;
} reflected_shaders[] = {
	{"plain", "vs_4_0", "float4 main(float4 at : POSITION, float2 uv : TEXCOORD1, uint id : SV_VertexID) : SV_Position { return at + uv.xyxy * id; }"},
	{"buffers", "vs_4_0",
		"struct part { float3 a; int b; float2x3 c; }; cbuffer second : register(b3) { float4x4 view; row_major float3x4 world; float scale = 2.5; }\n"
		"cbuffer first { int2 counts[3]; part parts[2]; bool on; float unused; float4 tail; }\n"
		"float lonely; float4 also[2];\n"
		"float4 main(float4 at : POSITION) : SV_Position { return mul(view, at) + mul(at.xyz, world) * scale + counts[1].x + parts[1].c[1].xyzz + (on ? tail : also[1]) + lonely; }"},
	{"textures", "ps_4_0",
		"Texture2D colors : register(t2); Texture2DArray<float2> layers; TextureCube<float3> sky; Texture2DMS<float4, 4> many; Buffer<uint4> words; Texture3D<int> solid;\n"
		"SamplerState smooth : register(s1); SamplerComparisonState compared; Texture2D shadow;\n"
		"struct both { float4 one : SV_Target0; float two : SV_Target1; float depth : SV_Depth; };\n"
		"both main(float4 at : SV_Position, float2 uv : TEXCOORD, nointerpolation int id : ID, bool front : SV_IsFrontFace) { both o; o.one = colors.Sample(smooth, uv) + layers.Sample(smooth, uv.xyx).xyxy +\n"
		"sky.SampleLevel(smooth, uv.xyx, 1).xyzz + many.Load(int2(at.xy), 1) + words[id] + solid.Load(int4(id, 0, 0, 0)); o.two = shadow.SampleCmp(compared, uv, 0.5) + shadow.SampleCmpLevelZero(compared, uv, 0.5) + front;\n"
		"o.depth = colors.SampleBias(smooth, uv, 1).x + colors.SampleGrad(smooth, uv, uv, uv).y; return o; }"},
	{"branches", "ps_4_1",
		"float limit; float4 rows[8]; Texture2D map; SamplerState take; float4 main(float4 at : SV_Position, float2 uv : UV, uint n : COUNT) : SV_Target { float4 sum = 0; float kept[4]; kept[0] = uv.x; kept[1] = uv.y; kept[2] = at.x; kept[3] = 1;\n"
		"[loop] for (uint i = 0; i < n; ++i) { if (rows[i].x > limit) break; sum += rows[i] * kept[i & 3]; } if (sum.x < 0) discard; [branch] if (limit > 1) sum += map.Gather(take, uv); return sum; }"},
	{"geometry", "gs_4_0",
		"struct v { float4 at : SV_Position; float2 uv : TEXCOORD; }; [maxvertexcount(7)] void main(triangle v i[3], uint id : SV_PrimitiveID, inout TriangleStream<v> o) { for (int n = 0; n < 3; ++n) { v a = i[n]; a.uv += id; o.Append(a); } o.RestartStrip(); }"},
	{"lines", "gs_5_0",
		"struct v { float4 at : SV_Position; uint layer : SV_RenderTargetArrayIndex; }; struct w { float3 extra : EXTRA; }; [instance(3)] [maxvertexcount(4)] void main(line float4 i[2] : AT, uint id : SV_GSInstanceID, inout PointStream<v> o, inout PointStream<w> p) {\n"
		"v a; a.at = i[0]; a.layer = id; o.Append(a); w b; b.extra = i[1].xyz; p.Append(b); }"},
	{"hull", "hs_5_0",
		"struct c { float3 at : AT; }; struct k { float e[3] : SV_TessFactor; float i : SV_InsideTessFactor; float3 more : MORE; }; k edges(InputPatch<c, 4> p, uint id : SV_PrimitiveID) { k o; o.e[0] = o.e[1] = o.e[2] = id; o.i = 2; o.more = p[0].at; return o; }\n"
		"[domain(\"tri\")] [partitioning(\"fractional_odd\")] [outputtopology(\"triangle_cw\")] [outputcontrolpoints(3)] [patchconstantfunc(\"edges\")] [maxtessfactor(8)]\n"
		"c main(InputPatch<c, 4> p, uint i : SV_OutputControlPointID) { c o; o.at = p[i].at + p[3].at; return o; }"},
	{"domain", "ds_5_0",
		"struct c { float3 at : AT; }; struct k { float e[4] : SV_TessFactor; float i[2] : SV_InsideTessFactor; }; [domain(\"quad\")] float4 main(k f, float2 where : SV_DomainLocation, const OutputPatch<c, 4> p) : SV_Position { return float4(lerp(p[0].at, p[3].at, where.x), where.y); }"},
	{"compute", "cs_5_0",
		"struct item { float3 at; uint id; }; StructuredBuffer<item> all : register(t1); RWStructuredBuffer<item> out1 : register(u2); AppendStructuredBuffer<uint> list; ConsumeStructuredBuffer<uint> eaten; ByteAddressBuffer raw; RWByteAddressBuffer rawout;\n"
		"RWTexture2D<float4> image; RWBuffer<uint> counts; groupshared uint shared1[16]; cbuffer how { uint step; double2 fine; min16float low; };\n"
		"[numthreads(4, 2, 3)] void main(uint3 id : SV_DispatchThreadID, uint at : SV_GroupIndex) { item i = all[id.x]; i.id += step; out1[at] = i; list.Append(eaten.Consume()); rawout.Store(at * 4, raw.Load(id.y * 4)); image[id.xy] = float(fine.x) * low;\n"
		"InterlockedAdd(counts[at], 2); shared1[at] = id.z; InterlockedMax(shared1[at], id.y); GroupMemoryBarrierWithGroupSync(); counts[at + 1] = shared1[0]; out1.IncrementCounter(); }"},
	{"classes", "ps_5_0",
		"interface light { float3 shine(float3 at); }; class lamp : light { float3 color; float3 shine(float3 at) { return color * at; } }; class sun : light { float3 way; float power; float3 shine(float3 at) { return way + at * power; } };\n"
		"light own[2]; cbuffer lights { lamp one; sun two; }; float4 main(float3 at : AT, uint n : N, uint mask : SV_Coverage, uint sample1 : SV_SampleIndex) : SV_Target { return float4(own[0].shine(at) + own[1].shine(at) + n, mask + sample1); }"},
	{"coverage", "ps_5_0",
		"struct o { float4 c : SV_Target2; uint m : SV_Coverage; float d : SV_DepthGreaterEqual; }; RWTexture2D<uint> hits : register(u3); [earlydepthstencil] o main(float4 at : SV_Position, linear centroid float2 a : A, noperspective float b : B, sample float c : C) { o r; hits[at.xy] = 1; r.c = a.xyxy + b + c;\n"
		"r.m = 1; r.d = 0.5; return r; }"},
	{"bits", "ps_5_0",
		"uint4 main(nointerpolation uint4 a : A, nointerpolation int4 b : B, float4 c : C) : SV_Target { uint4 r = a ^ (a << 3) | ~b; r += countbits(a) + reversebits(a) + firstbithigh(b) + asuint(f16tof32(a)) + f32tof16(c); r += uint4(c) + uint4(int4(c)) + asuint(float4(a) + float4(b));\n"
		"r = r > 5 ? r / a : r * a; return r + (b >> 2) + (c.x > c.y ? b : 0); }"},
	{"older", "vs_4_0_level_9_3", "float4x4 view; float4 tint; struct o { float4 at : SV_Position; float4 color : COLOR; }; o main(float4 at : POSITION, float4 color : COLOR) { o r; r.at = mul(at, view); r.color = color * tint; return r; }"},
	{"older pixel", "ps_4_0_level_9_1", "Texture2D map; SamplerState take; float4 main(float4 at : SV_Position, float4 color : COLOR, float2 uv : TEXCOORD) : SV_Target { return map.Sample(take, uv) * color; }"},
	{"spaces", "ps_5_1", "Texture2D many[4] : register(t0, space1); SamplerState take : register(s2); cbuffer how : register(b1, space2) { float4 tint; }; float4 main(float2 uv : UV, uint n : N) : SV_Target { return many[NonUniformResourceIndex(n)].Sample(take, uv) * tint; }"},
	{"nothing", "vs_5_0", "void main() {}"},
	{"textured", "ps_5_0",
		"tbuffer kept : register(t4) { float4 rows[4]; int last; }; struct deep { float x; float3 y; }; struct inner { deep d[2]; float z; }; cbuffer nested { inner in1; inner in2[2]; float after; uint3 three; uint one1; float2 h; };\n"
		"float4 main(uint n : N) : SV_Target { return rows[n] + last + in1.d[1].y.xyzz + in2[1].z + after + three.x + one1 + h.x; }"},
	{"level 1", "vs_4_0_level_9_1", "float4 tint; struct o { float4 at : SV_Position; float4 color : COLOR; }; o main(float4 at : POSITION) { o r; r.at = at; r.color = tint; return r; }"},
	{"level 3", "ps_4_0_level_9_3", "Texture2D map; SamplerComparisonState take; float4 main(float4 at : SV_Position, float2 uv : TEXCOORD) : SV_Target { return map.SampleCmp(take, uv, 0.5); }"},
	{"pointers", "ps_5_0",
		"interface light { float3 shine(float3 at); }; interface shade { float4 paint(float4 at); }; class lamp : light { float3 color; float3 shine(float3 at) { return color * at; } };\n"
		"class wall : shade { float4 tint; float4 paint(float4 at) { return at * tint; } }; class both : lamp, shade { float4 more; float4 paint(float4 at) { return at + more; } };\n"
		"light lights[3]; shade walls[2]; light last; cbuffer objects { lamp one; wall two; both three; }; cbuffer plain { float4 rest; };\n"
		"float4 main(float4 at : AT) : SV_Target { return walls[1].paint(float4(lights[2].shine(at.xyz) + last.shine(at.xyz), 1)) + walls[0].paint(rest); }"},
	{"stores", "vs_5_0", "RWBuffer<uint> seen : register(u1); float4 main(uint id : SV_VertexID) : SV_Position { seen[id] = 1; return id; }"},
	{"early compute", "cs_4_1", "struct item { uint4 all; }; StructuredBuffer<item> from; RWStructuredBuffer<item> to; [numthreads(2, 2, 1)] void main(uint3 id : SV_DispatchThreadID) { to[id.x] = from[id.y]; }"},
	{"doubles", "cs_5_0", "RWStructuredBuffer<double> to; [numthreads(1, 1, 1)] void main(uint3 id : SV_DispatchThreadID) { to[0] = to[1] / to[2] + (double)to[3]; }"},
	{"sums", "ps_5_0", "uint4 main(uint2 a : A, uint b : B, uint4 c : C) : SV_Target { return msad4(b, a, c); }"},
	{"many stores", "ps_5_0", "RWBuffer<uint> many[12] : register(u4); float4 main(uint n : N) : SV_Target { many[0][n] = 1; many[11][n] = 2; return 0; }"},
	{"mapped", "ps_5_0", "Texture2D map; SamplerState take; float4 main(float2 uv : UV) : SV_Target { uint state; float4 c = map.Sample(take, uv, int2(0, 0), 0.5, state); return CheckAccessFullyMapped(state) ? c : 0; }"},
	{"precise", "ps_4_0", "min16float4 main(min16float4 a : A, min10float2 b : B, min16uint c : C, min16int d : D) : SV_Target { return a * b.xyxy + c + d; }"},
};
