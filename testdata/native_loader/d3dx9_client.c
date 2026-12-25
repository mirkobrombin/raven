/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* The helper library of Direct3D 9: mathematics, pictures, shaders and effects, sprites, meshes, skins, scenes in files and animations.
 * What is expected here is what the library of the DirectX redistributable answers. */
#define COBJMACROS
#include <initguid.h>
#include <windows.h>
#include <d3dx9.h>

#define CHECK(condition) check(!!(condition), __LINE__)
#define NEED(condition) do { if (!check(!!(condition), __LINE__)) return; } while (0)
#define CALL(object, method, ...) (object)->lpVtbl->method(object, ##__VA_ARGS__)
#define COUNT(array) (sizeof (array) / sizeof *(array))

static int checks, failures;
static IDirect3DDevice9 *device;

static void say(const char *text)
{
	DWORD done;
	WriteFile(GetStdHandle(STD_OUTPUT_HANDLE), text, lstrlenA(text), &done, NULL);
}

static BOOL check(BOOL fine, int line)
{
	char text[64];
	++checks;
	if (!fine) {
		++failures;
		wsprintfA(text, "FAIL at line %d\r\n", line);
		say(text);
	}
	return fine;
}

static BOOL near_to(float a, float b)
{
	return a - b < 0.0005f && b - a < 0.0005f;
}

static BOOL all_near(const void *values, const float *expected, UINT count)
{
	for (UINT index = 0; index < count; ++index)
		if (!near_to(((const float *)values)[index], expected[index]))
			return FALSE;
	return TRUE;
}

#define SAME(object, ...) all_near(&(object), (const float[]){__VA_ARGS__}, sizeof (object) / sizeof(float))

static void mathematics(void)
{
	D3DXMATRIX first, second, third;
	D3DXQUATERNION turn, other;
	D3DXVECTOR3 scale, move, point = {1, 2, 3};
	D3DXVECTOR4 out;
	D3DXPLANE plane;
	float determinant, harmonics[9];
	D3DXFLOAT16 half;
	D3DXMatrixRotationYawPitchRoll(&first, 0.5f, 0.25f, 0.125f);
	D3DXMatrixTranslation(&second, 4, 5, 6);
	D3DXMatrixMultiply(&third, &first, &second);
	CHECK(D3DXMatrixInverse(&second, &determinant, &third) && near_to(determinant, 1));
	D3DXMatrixMultiply(&first, &third, &second);
	CHECK(D3DXMatrixIsIdentity(&first) || SAME(first, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1));
	D3DXMatrixPerspectiveFovLH(&first, D3DX_PI / 2, 2, 1, 11);
	CHECK(SAME(first, 0.5f, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1.1f, 1, 0, 0, -1.1f, 0));
	D3DXMatrixScaling(&first, 2, 3, 4);
	D3DXMatrixRotationZ(&second, D3DX_PI / 2);
	D3DXMatrixMultiply(&third, &first, &second);
	third._41 = 7;
	CHECK(D3DXMatrixDecompose(&scale, &turn, &move, &third) == D3D_OK && SAME(scale, 2, 3, 4) && SAME(move, 7, 0, 0));
	CHECK(SAME(turn, 0, 0, 0.70711f, 0.70711f));
	D3DXQuaternionIdentity(&other);
	D3DXQuaternionSlerp(&other, &other, &turn, 0.5f);
	CHECK(SAME(other, 0, 0, 0.38268f, 0.92388f));
	D3DXVec3Transform(&out, &point, &third);
	CHECK(SAME(out, 1, 2, 12, 1));
	D3DXPlaneFromPoints(&plane, &(D3DXVECTOR3){0, 1, 0}, &(D3DXVECTOR3){0, 1, 1}, &(D3DXVECTOR3){1, 1, 0});
	CHECK(SAME(plane, 0, 1, 0, -1));
	CHECK(D3DXPlaneIntersectLine(&point, &plane, &(D3DXVECTOR3){0, 0, 0}, &(D3DXVECTOR3){2, 2, 2}) && SAME(point, 1, 1, 1));
	D3DXVec3CatmullRom(&point, &(D3DXVECTOR3){0, 0, 0}, &(D3DXVECTOR3){1, 0, 0}, &(D3DXVECTOR3){2, 4, 0}, &(D3DXVECTOR3){3, 0, 0}, 0.5f);
	CHECK(SAME(point, 1.5f, 2.25f, 0));
	D3DXSHEvalDirection(harmonics, 3, &(D3DXVECTOR3){0, 0, 1});
	CHECK(SAME(harmonics, 0.282095f, 0, 0.488603f, 0, 0, 0, 0.630783f, 0, 0));
	D3DXFloat32To16Array(&half, &(float){-1.5f}, 1);
	CHECK(*(WORD *)&half == 0xbe00);
	CHECK(near_to(D3DXFresnelTerm(0.5f, 1.5f), 0.089187f));
	CHECK(D3DXCheckVersion(D3D_SDK_VERSION, D3DX_SDK_VERSION) && !D3DXCheckVersion(D3D_SDK_VERSION, 1));
}

/* ---- pictures ---- */

/* Two by two pixels of 24 bits: red and green above blue and white. */
static const BYTE bitmap[] = {'B', 'M', 70, 0, 0, 0, 0, 0, 0, 0, 54, 0, 0, 0, 40, 0, 0, 0, 2, 0, 0, 0, 2, 0, 0, 0, 1, 0, 24, 0, 0, 0, 0, 0, 16, 0, 0, 0,
	0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 255, 0, 0, 255, 255, 255, 0, 0, 0, 0, 255, 0, 255, 0, 0, 0};

static DWORD pixel(IDirect3DTexture9 *texture, UINT level, UINT x, UINT y)
{
	D3DLOCKED_RECT locked;
	if (FAILED(CALL(texture, LockRect, level, &locked, NULL, D3DLOCK_READONLY)))
		return 0xdeadbeef;
	const DWORD out = *(const DWORD *)((const BYTE *)locked.pBits + y * locked.Pitch + x * 4);
	CALL(texture, UnlockRect, level);
	return out;
}

static BOOL close_color(DWORD a, DWORD b, int within)
{
	for (UINT shift = 0; shift < 32; shift += 8) {
		const int away = (int)(a >> shift & 255) - (int)(b >> shift & 255);
		if (away > within || away < -within)
			return FALSE;
	}
	return TRUE;
}

static void WINAPI fill(D3DXVECTOR4 *out, const D3DXVECTOR2 *place, const D3DXVECTOR2 *size, void *data)
{
	*out = (D3DXVECTOR4){place->x, place->y, *(const float *)data, 1};
}

static void pictures(void)
{
	IDirect3DTexture9 *texture, *again;
	IDirect3DSurface9 *surface, *packed;
	IDirect3DTexture9 *blocks;
	D3DXIMAGE_INFO info;
	D3DSURFACE_DESC desc;
	ID3DXBuffer *file;
	NEED(D3DXCreateTextureFromFileInMemoryEx(device, bitmap, sizeof bitmap, D3DX_DEFAULT_NONPOW2, D3DX_DEFAULT_NONPOW2, 2, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED,
		D3DX_FILTER_NONE, D3DX_FILTER_BOX, 0xff00ff00, &info, NULL, &texture) == D3D_OK);
	CHECK(info.Width == 2 && info.Height == 2 && info.Depth == 1 && info.MipLevels == 1 && info.Format == D3DFMT_R8G8B8);
	CHECK(info.ResourceType == D3DRTYPE_TEXTURE && info.ImageFileFormat == D3DXIFF_BMP);
	CHECK(pixel(texture, 0, 0, 0) == 0xffff0000 && pixel(texture, 0, 0, 1) == 0xff0000ff && pixel(texture, 0, 1, 1) == 0xffffffff);
	CHECK(!pixel(texture, 0, 1, 0));
	CHECK(CALL(texture, GetLevelCount) == 2 && close_color(pixel(texture, 1, 0, 0), 0xbf804080, 2));
	for (D3DXIMAGE_FILEFORMAT kind = D3DXIFF_BMP; kind <= D3DXIFF_DDS; ++kind) {
		if (kind == D3DXIFF_TGA)
			continue;
		if (!CHECK(D3DXSaveTextureToFileInMemory(&file, kind, (IDirect3DBaseTexture9 *)texture, NULL) == D3D_OK))
			continue;
		CHECK(D3DXGetImageInfoFromFileInMemory(CALL(file, GetBufferPointer), CALL(file, GetBufferSize), &info) == D3D_OK && info.ImageFileFormat == kind);
		CHECK(info.Width == 2 && info.Height == 2);
		if (CHECK(D3DXCreateTextureFromFileInMemory(device, CALL(file, GetBufferPointer), CALL(file, GetBufferSize), &again) == D3D_OK)) {
			CALL(again, GetLevelDesc, 0, &desc);
			CHECK(desc.Width == 2 && desc.Height == 2);
			if (kind != D3DXIFF_JPG && (desc.Format == D3DFMT_A8R8G8B8 || desc.Format == D3DFMT_X8R8G8B8))
				CHECK(close_color(pixel(again, 0, 0, 0) | 0xff000000, 0xffff0000, 1) && close_color(pixel(again, 0, 0, 1) | 0xff000000, 0xff0000ff, 1));
			CALL(again, Release);
		}
		CALL(file, Release);
	}
	/* A block of four by four is what the pixels are packed into. */
	NEED(D3DXCreateTexture(device, 8, 8, 0, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &again) == D3D_OK);
	CHECK(D3DXFillTexture(again, fill, &(float){0.5f}) == D3D_OK);
	CHECK(close_color(pixel(again, 0, 0, 0), 0xff101080, 1) && close_color(pixel(again, 0, 7, 0), 0xffef1080, 1) && close_color(pixel(again, 3, 0, 0), 0xff808080, 1));
	CHECK(D3DXFilterTexture((IDirect3DBaseTexture9 *)again, NULL, 0, D3DX_DEFAULT) == D3D_OK && close_color(pixel(again, 3, 0, 0), 0xff808080, 2));
	NEED(D3DXCreateTexture(device, 8, 8, 1, 0, D3DFMT_DXT1, D3DPOOL_MANAGED, &blocks) == D3D_OK && CALL(blocks, GetSurfaceLevel, 0, &packed) == D3D_OK);
	CALL(texture, GetSurfaceLevel, 0, &surface);
	const DWORD plain[] = {0xffff0000, 0xffff0000, 0xff0000ff, 0xff0000ff};
	CHECK(D3DXLoadSurfaceFromMemory(packed, NULL, NULL, plain, D3DFMT_A8R8G8B8, 8, NULL, &(RECT){0, 0, 2, 2}, D3DX_FILTER_POINT, 0) == D3D_OK);
	CHECK(D3DXLoadSurfaceFromSurface(surface, NULL, NULL, packed, NULL, NULL, D3DX_FILTER_BOX, 0) == D3D_OK);
	CHECK(close_color(pixel(texture, 0, 0, 0), 0xffef0010, 1) && close_color(pixel(texture, 0, 1, 1), 0xff1000ef, 1));
	CHECK(D3DXGetImageInfoFromFileInMemory("nothing of a picture", 20, &info) == D3DXERR_INVALIDDATA);
	CHECK(D3DXCreateTextureFromFileA(device, "missing.bmp", &again) == D3DXERR_INVALIDDATA);
	CALL(surface, Release);
	CALL(packed, Release);
	CALL(blocks, Release);
	CALL(texture, Release);
}

/* ---- shaders and effects ---- */

static const char shader[] =
	"float4x4 world; float4 tint = {1, 0.5, 0.25, 1}; float weights[3]; bool lit;\n"
	"float4 main(float4 p : POSITION, out float4 c : COLOR0) : POSITION\n"
	"{ c = tint * weights[2]; if (lit) c += weights[0]; return mul(p, world); }\n";

static void shaders(void)
{
	ID3DXConstantTable *table = NULL;
	ID3DXBuffer *code = NULL, *errors = NULL, *text = NULL;
	IDirect3DVertexShader9 *made;
	D3DXCONSTANTTABLE_DESC desc;
	D3DXCONSTANT_DESC constant;
	D3DXMATRIX matrix;
	float read[16];
	UINT count = 1;
	const HRESULT result = D3DXCompileShader(shader, sizeof shader - 1, NULL, NULL, "main", "vs_2_0", 0, &code, &errors, &table);
	if (FAILED(result) && errors)
		say(CALL(errors, GetBufferPointer));
	NEED(result == D3D_OK && code && table);
	const DWORD *const words = CALL(code, GetBufferPointer);
	CHECK(D3DXGetShaderVersion(words) == D3DVS_VERSION(2, 0) && D3DXGetShaderSize(words) == CALL(code, GetBufferSize));
	CHECK(CALL(table, GetDesc, &desc) == D3D_OK && desc.Constants == 4 && desc.Version == D3DVS_VERSION(2, 0));
	D3DXHANDLE world = CALL(table, GetConstantByName, NULL, "world"), tint = CALL(table, GetConstantByName, NULL, "tint");
	CHECK(world && tint && CALL(table, GetConstantByName, NULL, "weights[1]") && !CALL(table, GetConstantByName, NULL, "none"));
	CHECK(CALL(table, GetConstantDesc, world, &constant, &count) == D3D_OK && count == 1);
	CHECK(constant.Class == D3DXPC_MATRIX_COLUMNS && constant.Type == D3DXPT_FLOAT && constant.Rows == 4 && constant.Columns == 4 && constant.RegisterCount == 4);
	CHECK(constant.RegisterSet == D3DXRS_FLOAT4 && constant.Bytes == 64 && constant.Elements == 1 && !lstrcmpA(constant.Name, "world"));
	const UINT first = constant.RegisterIndex;
	D3DXMatrixTranslation(&matrix, 2, 3, 4);
	CHECK(CALL(table, SetMatrix, device, world, &matrix) == D3D_OK);
	CHECK(IDirect3DDevice9_GetVertexShaderConstantF(device, first, read, 4) == D3D_OK && SAME(read, 1, 0, 0, 2, 0, 1, 0, 3, 0, 0, 1, 4, 0, 0, 0, 1));
	CHECK(CALL(table, SetDefaults, device) == D3D_OK && CALL(table, GetConstantDesc, tint, &constant, &count) == D3D_OK);
	CHECK(IDirect3DDevice9_GetVertexShaderConstantF(device, constant.RegisterIndex, read, 1) == D3D_OK && all_near(read, (float[]){1, 0.5f, 0.25f, 1}, 4));
	CHECK(CALL(table, SetFloatArray, device, "weights", (float[]){5, 6, 7}, 3) == D3D_OK && CALL(table, GetConstantDesc, "weights", &constant, &count) == D3D_OK);
	CHECK(IDirect3DDevice9_GetVertexShaderConstantF(device, constant.RegisterIndex, read, 3) == D3D_OK && near_to(read[0], 5) && near_to(read[8], 7));
	CHECK(IDirect3DDevice9_CreateVertexShader(device, words, &made) == D3D_OK && !IDirect3DVertexShader9_Release(made));
	CHECK(D3DXDisassembleShader(words, FALSE, NULL, &text) == D3D_OK && CALL(text, GetBufferSize) > 20);
	CALL(text, Release);
	CALL(table, Release);
	CALL(code, Release);
	code = NULL;
	CHECK(FAILED(D3DXCompileShader("float4 main() : COLOR { return missing; }", 41, NULL, NULL, "main", "ps_2_0", 0, &code, &errors, &table)) && errors && !code);
	CALL(errors, Release);
	static const char assembly[] = "vs_1_1\ndcl_position v0\ndef c1, 1, 2, 3, 4\nmov oPos, v0\nmov oD0, c1\n";
	CHECK(D3DXAssembleShader(assembly, sizeof assembly - 1, NULL, NULL, 0, &code, NULL) == D3D_OK && *(DWORD *)CALL(code, GetBufferPointer) == D3DVS_VERSION(1, 1));
	CALL(code, Release);
}

static const char effect_text[] =
	"shared float4 light = {1, 2, 3, 4};\n"
	"float4x4 world : WORLD; float amount < string about = \"how much\"; float low = 0.25; > = 0.5; int count = 3;\n"
	"texture picture; sampler picked = sampler_state { Texture = <picture>; MinFilter = LINEAR; AddressU = CLAMP; };\n"
	"struct part { float3 place; float size; } parts[2];\n"
	"float4 vs(float4 p : POSITION, out float2 t : TEXCOORD0) : POSITION { t = p.xy * (amount * 2 + 1); return mul(p, world) + float4(parts[1].place, 0); }\n"
	"float4 ps(float2 t : TEXCOORD0) : COLOR { return tex2D(picked, t) * light; }\n"
	"technique first < int order = 7; > { pass one { VertexShader = compile vs_2_0 vs(); PixelShader = compile ps_2_0 ps(); ZEnable = FALSE; AlphaRef = (count * 2); }\n"
	"	pass two { CullMode = NONE; } }\n"
	"technique second { pass only { FillMode = WIREFRAME; } }\n";

static void effects(void)
{
	ID3DXEffect *effect = NULL, *clone = NULL;
	ID3DXEffectPool *pool = NULL;
	ID3DXBuffer *errors = NULL;
	IDirect3DTexture9 *texture;
	IDirect3DBaseTexture9 *held = NULL;
	D3DXEFFECT_DESC desc;
	D3DXPARAMETER_DESC parameter;
	D3DXTECHNIQUE_DESC technique;
	D3DXVECTOR4 vector;
	D3DXMATRIX matrix, back;
	D3DXHANDLE part;
	const char *text;
	DWORD state;
	UINT passes = 0;
	float number = 0, read[16];
	CHECK(D3DXCreateEffectPool(&pool) == D3D_OK);
	const HRESULT result = D3DXCreateEffect(device, effect_text, sizeof effect_text - 1, NULL, NULL, 0, pool, &effect, &errors);
	if (FAILED(result) && errors)
		say(CALL(errors, GetBufferPointer));
	NEED(result == D3D_OK && effect);
	CHECK(CALL(effect, GetDesc, &desc) == D3D_OK && desc.Parameters == 7 && desc.Techniques == 2);
	const D3DXHANDLE world = CALL(effect, GetParameterBySemantic, NULL, "WORLD"), amount = CALL(effect, GetParameterByName, NULL, "amount");
	CHECK(world && world == CALL(effect, GetParameterByName, NULL, "world") && amount);
	CHECK(CALL(effect, GetParameterDesc, amount, &parameter) == D3D_OK && parameter.Class == D3DXPC_SCALAR && parameter.Type == D3DXPT_FLOAT && parameter.Annotations == 2);
	CHECK((part = CALL(effect, GetAnnotationByName, amount, "about")) && CALL(effect, GetString, part, &text) == D3D_OK && !lstrcmpA(text, "how much"));
	CHECK((part = CALL(effect, GetAnnotation, amount, 1)) && CALL(effect, GetFloat, part, &number) == D3D_OK && near_to(number, 0.25f));
	CHECK(CALL(effect, GetFloat, "amount", &number) == D3D_OK && near_to(number, 0.5f));
	CHECK(CALL(effect, SetVector, "parts[1].place", &(D3DXVECTOR4){9, 8, 7, 6}) == D3D_OK && CALL(effect, GetFloatArray, "parts[1].place", read, 3) == D3D_OK);
	CHECK(near_to(read[0], 9) && near_to(read[2], 7));
	D3DXMatrixTranslation(&matrix, 1, 2, 3);
	CHECK(CALL(effect, SetMatrix, world, &matrix) == D3D_OK && CALL(effect, GetMatrixTranspose, world, &back) == D3D_OK && near_to(back._14, 1) && near_to(back._34, 3));
	CHECK((part = CALL(effect, GetTechnique, 0)) && CALL(effect, GetTechniqueDesc, part, &technique) == D3D_OK && technique.Passes == 2 && technique.Annotations == 1);
	CHECK(!lstrcmpA(technique.Name, "first") && CALL(effect, ValidateTechnique, "first") == D3D_OK);
	CHECK(CALL(effect, GetCurrentTechnique) == CALL(effect, GetTechniqueByName, "first"));
	NEED(D3DXCreateTexture(device, 4, 4, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &texture) == D3D_OK);
	CHECK(CALL(effect, SetTexture, "picture", (IDirect3DBaseTexture9 *)texture) == D3D_OK);
	IDirect3DDevice9_SetRenderState(device, D3DRS_ZENABLE, TRUE);
	IDirect3DDevice9_SetRenderState(device, D3DRS_CULLMODE, D3DCULL_CW);
	CHECK(CALL(effect, Begin, &passes, 0) == D3D_OK && passes == 2 && CALL(effect, BeginPass, 0) == D3D_OK);
	CHECK(IDirect3DDevice9_GetRenderState(device, D3DRS_ZENABLE, &state) == D3D_OK && !state);
	CHECK(IDirect3DDevice9_GetRenderState(device, D3DRS_ALPHAREF, &state) == D3D_OK && state == 6);
	CHECK(IDirect3DDevice9_GetTexture(device, 0, &held) == D3D_OK && held == (IDirect3DBaseTexture9 *)texture);
	if (held)
		CALL(held, Release);
	CHECK(IDirect3DDevice9_GetSamplerState(device, 0, D3DSAMP_ADDRESSU, &state) == D3D_OK && state == D3DTADDRESS_CLAMP);
	CHECK(IDirect3DDevice9_GetPixelShaderConstantF(device, 0, read, 1) == D3D_OK && all_near(read, (float[]){1, 2, 3, 4}, 4));
	/* A change in a pass reaches the device when it is committed. */
	CHECK(CALL(effect, SetVector, "light", &(D3DXVECTOR4){5, 6, 7, 8}) == D3D_OK && CALL(effect, CommitChanges) == D3D_OK);
	CHECK(IDirect3DDevice9_GetPixelShaderConstantF(device, 0, read, 1) == D3D_OK && all_near(read, (float[]){5, 6, 7, 8}, 4));
	CHECK(CALL(effect, EndPass) == D3D_OK && CALL(effect, BeginPass, 1) == D3D_OK);
	CHECK(IDirect3DDevice9_GetRenderState(device, D3DRS_CULLMODE, &state) == D3D_OK && state == D3DCULL_NONE);
	CHECK(CALL(effect, EndPass) == D3D_OK && CALL(effect, End) == D3D_OK);
	CHECK(IDirect3DDevice9_GetRenderState(device, D3DRS_CULLMODE, &state) == D3D_OK && state == D3DCULL_CW);
	CHECK(IDirect3DDevice9_GetRenderState(device, D3DRS_ZENABLE, &state) == D3D_OK && state == TRUE);
	/* What is shared in a pool is one value for all of its effects. */
	if (CHECK(D3DXCreateEffect(device, "shared float4 light; technique t { pass p { } }", 47, NULL, NULL, 0, pool, &clone, NULL) == D3D_OK)) {
		CHECK(CALL(clone, GetVector, "light", &vector) == D3D_OK && SAME(vector, 5, 6, 7, 8));
		CALL(clone, Release);
	}
	if (CHECK(CALL(effect, CloneEffect, device, &clone) == D3D_OK)) {
		CHECK(CALL(clone, SetFloat, "amount", 2) == D3D_OK && CALL(effect, GetFloat, "amount", &number) == D3D_OK && near_to(number, 0.5f));
		CALL(clone, Release);
	}
	D3DXHANDLE block;
	CHECK(CALL(effect, BeginParameterBlock) == D3D_OK && CALL(effect, SetFloat, "amount", 4) == D3D_OK && (block = CALL(effect, EndParameterBlock)));
	CHECK(CALL(effect, SetFloat, "amount", 1) == D3D_OK && CALL(effect, ApplyParameterBlock, block) == D3D_OK);
	CHECK(CALL(effect, GetFloat, "amount", &number) == D3D_OK && near_to(number, 4));
	CHECK(FAILED(D3DXCreateEffect(device, "technique t { pass p { Nothing = 1; } }", 39, NULL, NULL, 0, NULL, &clone, &errors)));
	CHECK(!CALL(effect, Release));
	CALL(pool, Release);
	CHECK(!CALL(texture, Release));
}

/* ---- drawing ---- */

static DWORD target_pixel(IDirect3DSurface9 *target, UINT x, UINT y)
{
	IDirect3DSurface9 *copy;
	D3DLOCKED_RECT locked;
	DWORD out = 0xdeadbeef;
	if (FAILED(IDirect3DDevice9_CreateOffscreenPlainSurface(device, 64, 64, D3DFMT_A8R8G8B8, D3DPOOL_SYSTEMMEM, &copy, NULL)))
		return out;
	if (SUCCEEDED(IDirect3DDevice9_GetRenderTargetData(device, target, copy)) && SUCCEEDED(CALL(copy, LockRect, &locked, NULL, D3DLOCK_READONLY))) {
		out = *(const DWORD *)((const BYTE *)locked.pBits + y * locked.Pitch + x * 4) | 0xff000000;
		CALL(copy, UnlockRect);
	}
	CALL(copy, Release);
	return out;
}

static void drawing(void)
{
	IDirect3DTexture9 *texture, *picture;
	IDirect3DSurface9 *target;
	ID3DXRenderToSurface *render;
	ID3DXSprite *sprite;
	ID3DXFont *font;
	ID3DXLine *line;
	D3DXFONT_DESCA desc;
	D3DXMATRIX matrix;
	RECT rect = {0, 0, 64, 64};
	NEED(D3DXCreateTexture(device, 64, 64, 1, D3DUSAGE_RENDERTARGET, D3DFMT_A8R8G8B8, D3DPOOL_DEFAULT, &texture) == D3D_OK);
	NEED(D3DXCreateTextureFromFileInMemoryEx(device, bitmap, sizeof bitmap, 0, 0, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, D3DX_FILTER_NONE, D3DX_FILTER_NONE, 0, NULL, NULL,
		&picture) == D3D_OK);
	CALL(texture, GetSurfaceLevel, 0, &target);
	NEED(D3DXCreateRenderToSurface(device, 64, 64, D3DFMT_A8R8G8B8, FALSE, D3DFMT_UNKNOWN, &render) == D3D_OK);
	NEED(D3DXCreateSprite(device, &sprite) == D3D_OK);
	NEED(D3DXCreateLine(device, &line) == D3D_OK);
	NEED(D3DXCreateFontA(device, 20, 0, FW_BOLD, 1, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, DEFAULT_QUALITY, DEFAULT_PITCH, "Arial", &font) == D3D_OK);
	CHECK(CALL(font, GetDescA, &desc) == D3D_OK && desc.Height == 20 && desc.Weight == FW_BOLD);
	CHECK(CALL(render, BeginScene, target, NULL) == D3D_OK);
	IDirect3DDevice9_Clear(device, 0, NULL, D3DCLEAR_TARGET, 0xff000000, 1, 0);
	CHECK(CALL(sprite, Draw, picture, NULL, NULL, NULL, 0xffffffff) == D3DERR_INVALIDCALL);
	CHECK(CALL(sprite, Begin, D3DXSPRITE_ALPHABLEND) == D3D_OK && CALL(sprite, Begin, 0) == D3DERR_INVALIDCALL);
	CHECK(CALL(sprite, Draw, picture, NULL, NULL, &(D3DXVECTOR3){10, 10, 0}, 0xffffffff) == D3D_OK);
	D3DXMatrixScaling(&matrix, 4, 4, 1);
	CHECK(CALL(sprite, SetTransform, &matrix) == D3D_OK);
	CHECK(CALL(sprite, Draw, picture, &(RECT){0, 0, 1, 1}, &(D3DXVECTOR3){0.5f, 0.5f, 0}, &(D3DXVECTOR3){5, 5, 0}, 0xff808080) == D3D_OK);
	CHECK(CALL(sprite, End) == D3D_OK);
	CHECK(CALL(line, SetWidth, 3) == D3D_OK && CALL(line, Begin) == D3D_OK);
	CHECK(CALL(line, Draw, (D3DXVECTOR2[]){{40, 50}, {60, 50}}, 2, 0xff00ffff) == D3D_OK && CALL(line, End) == D3D_OK);
	const INT height = CALL(font, DrawTextA, NULL, "MM", -1, &rect, DT_CALCRECT, 0xffffffff);
	CHECK(height > 10 && height < 30 && rect.right > 10 && rect.right < 60 && rect.bottom == height);
	OffsetRect(&rect, 30, 0);
	CHECK(CALL(font, DrawTextA, NULL, "MM", -1, &rect, DT_NOCLIP, 0xff00ff00) == height);
	CHECK(CALL(render, EndScene, D3DX_FILTER_NONE) == D3D_OK);
	CHECK(target_pixel(target, 10, 10) == 0xffff0000 && target_pixel(target, 11, 10) == 0xff00ff00 && target_pixel(target, 10, 11) == 0xff0000ff);
	CHECK(target_pixel(target, 12, 12) == 0xff000000 && close_color(target_pixel(target, 19, 19), 0xff800000, 1));
	CHECK(target_pixel(target, 23, 23) == 0xff000000 && target_pixel(target, 17, 17) == 0xff000000);
	CHECK(target_pixel(target, 50, 50) == 0xff00ffff && target_pixel(target, 50, 53) == 0xff000000 && target_pixel(target, 38, 50) == 0xff000000);
	UINT green = 0;
	for (UINT x = 30; x < 60; ++x)
		green += target_pixel(target, x, height / 2) == 0xff00ff00;
	CHECK(green >= 4 && green < 25);
	CHECK(!CALL(font, Release) && !CALL(line, Release) && !CALL(sprite, Release) && !CALL(render, Release));
	CALL(target, Release);
	CALL(picture, Release);
	CALL(texture, Release);
}

/* ---- meshes ---- */

static void meshes(void)
{
	ID3DXMesh *box, *sphere, *made = NULL;
	ID3DXBuffer *adjacency = NULL, *hits = NULL, *remap = NULL;
	D3DXVECTOR3 low, high;
	D3DXATTRIBUTERANGE table[4];
	DWORD count = 4, face = 99, points[24], joined[36], hit_count = 0, *attributes;
	float radius = 0, u, v, away = 0;
	WINBOOL hit = FALSE;
	void *data;
	NEED(D3DXCreateBox(device, 2, 4, 6, &box, &adjacency) == D3D_OK);
	CHECK(CALL(box, GetNumFaces) == 12 && CALL(box, GetNumVertices) == 24 && CALL(box, GetFVF) == (D3DFVF_XYZ | D3DFVF_NORMAL) && CALL(adjacency, GetBufferSize) == 144);
	CALL(box, LockVertexBuffer, D3DLOCK_READONLY, &data);
	CHECK(D3DXComputeBoundingBox(data, 24, 24, &low, &high) == D3D_OK && SAME(low, -1, -2, -3) && SAME(high, 1, 2, 3));
	CHECK(D3DXComputeBoundingSphere(data, 24, 24, &low, &radius) == D3D_OK && SAME(low, 0, 0, 0) && near_to(radius, 3.741657f));
	CALL(box, UnlockVertexBuffer);
	CHECK(CALL(box, GenerateAdjacency, 0.001f, joined) == D3D_OK && !memcmp(joined, CALL(adjacency, GetBufferPointer), sizeof joined));
	CHECK(CALL(box, ConvertAdjacencyToPointReps, joined, points) == D3D_OK);
	UINT corners = 0;
	for (UINT index = 0; index < 24; ++index)
		corners += points[index] == index;
	CHECK(corners == 8);
	CHECK(D3DXIntersect((ID3DXBaseMesh *)box, &(D3DXVECTOR3){0.5f, 0.5f, -10}, &(D3DXVECTOR3){0, 0, 1}, &hit, &face, &u, &v, &away, &hits, &hit_count) == D3D_OK);
	CHECK(hit && hit_count == 2 && near_to(away, 7));
	if (hits)
		CALL(hits, Release);
	CHECK(CALL(box, LockAttributeBuffer, 0, &attributes) == D3D_OK);
	for (UINT index = 0; index < 12; ++index)
		attributes[index] = index % 2;
	CALL(box, UnlockAttributeBuffer);
	CHECK(CALL(box, Optimize, D3DXMESHOPT_ATTRSORT | D3DXMESH_MANAGED, joined, NULL, NULL, &remap, &made) == D3D_OK);
	if (made) {
		CHECK(CALL(made, GetAttributeTable, table, &count) == D3D_OK && count == 2 && table[0].AttribId == 0 && table[1].AttribId == 1);
		CHECK(table[0].FaceCount == 6 && table[1].FaceStart == 6 && CALL(made, GetNumFaces) == 12);
		CALL(made, Release);
		CALL(remap, Release);
	}
	CHECK(CALL(box, CloneMeshFVF, D3DXMESH_MANAGED | D3DXMESH_32BIT, D3DFVF_XYZ | D3DFVF_TEX1, device, &made) == D3D_OK && CALL(made, GetNumBytesPerVertex) == 20);
	CALL(made, Release);
	NEED(D3DXCreateSphere(device, 2, 8, 4, &sphere, NULL) == D3D_OK);
	CHECK(CALL(sphere, GetNumFaces) == 48 && CALL(sphere, GetNumVertices) == 26);
	ID3DXMesh *whole;
	NEED(D3DXCreateBox(device, 1, 1, 1, &whole, NULL) == D3D_OK);
	NEED(D3DXConcatenateMeshes((ID3DXMesh *[]){whole, sphere}, 2, D3DXMESH_MANAGED, NULL, NULL, NULL, device, &made) == D3D_OK);
	CALL(whole, Release);
	CHECK(CALL(made, GetNumFaces) == 60 && CALL(made, GetNumVertices) == 50 && D3DXComputeNormals((ID3DXBaseMesh *)made, NULL) == D3D_OK);
	CALL(made, Release);
	CHECK(D3DXCreateTorus(device, 1, 3, 5, 6, &made, NULL) == D3D_OK && CALL(made, GetNumFaces) == 60 && CALL(made, GetNumVertices) == 30);
	CALL(made, Release);
	CHECK(D3DXCreateCylinder(device, 1, 2, 3, 6, 2, &made, NULL) == D3D_OK && CALL(made, GetNumFaces) == 36 && CALL(made, GetNumVertices) == 32);
	CALL(made, Release);
	CHECK(D3DXCreateTeapot(device, &made, NULL) == D3D_OK && CALL(made, GetNumFaces) > 500);
	CALL(made, Release);
	CALL(adjacency, Release);
	CHECK(!CALL(sphere, Release) && !CALL(box, Release));
}

/* A square of two triangles whose corners bend outward. */
static void surfaces(void)
{
	static const struct { float place[3], normal[3], texture[2]; } corners[] = {{{0, 0, 0}, {-0.6f, -0.6f, 0.529f}, {0, 0}}, {{3, 0, 0}, {0.6f, -0.6f, 0.529f}, {1, 0}},
		{{0, 3, 0}, {-0.6f, 0.6f, 0.529f}, {0, 1}}, {{3, 3, 0}, {0.6f, 0.6f, 0.529f}, {1, 1}}};
	static const WORD faces[] = {0, 1, 2, 2, 1, 3};
	static const DWORD adjacency[] = {-1, 1, -1, 0, -1, -1};
	static const D3DVERTEXELEMENT9 elements[] = {{0, 0, D3DDECLTYPE_FLOAT3, 0, D3DDECLUSAGE_POSITION, 0}, D3DDECL_END()};
	ID3DXMesh *square, *cut = NULL, *text = NULL;
	ID3DXBuffer *joined = NULL;
	IDirect3DVertexBuffer9 *points;
	GLYPHMETRICSFLOAT glyphs[2];
	float *place;
	DWORD face_count, vertex_count;
	WORD *indices;
	void *data;
	NEED(D3DXCreateMeshFVF(2, 4, D3DXMESH_MANAGED, D3DFVF_XYZ | D3DFVF_NORMAL | D3DFVF_TEX1, device, &square) == D3D_OK);
	CALL(square, LockVertexBuffer, 0, &data);
	memcpy(data, corners, sizeof corners);
	CALL(square, UnlockVertexBuffer);
	CALL(square, LockIndexBuffer, 0, &data);
	memcpy(data, faces, sizeof faces);
	CALL(square, UnlockIndexBuffer);
	if (CHECK(D3DXTessellateNPatches(square, adjacency, 3, FALSE, &cut, &joined) == D3D_OK)) {
		CHECK(CALL(cut, GetNumFaces) == 18 && CALL(cut, LockVertexBuffer, D3DLOCK_READONLY, (void **)&place) == D3D_OK);
		CHECK(all_near(&place[4 * 8], (float[]){0.92f, -0.24f, 0.2116f, -0.2f, -0.6f, 0.529f, 0.33333f, 0}, 8));
		CHECK(all_near(&place[7 * 8], (float[]){0.88f, 0.88f, 0.4232f, -0.2f, -0.2f, 0.529f, 0.33333f, 0.33333f}, 8));
		CHECK(all_near(&place[15 * 8], (float[]){3.24f, 2.08f, 0.2116f, 0.6f, 0.2f, 0.529f, 1, 0.66667f}, 8));
		CALL(cut, UnlockVertexBuffer);
		CALL(cut, LockIndexBuffer, D3DLOCK_READONLY, (void **)&indices);
		CHECK(!memcmp(&indices[27], (const WORD[]){2, 10, 11, 10, 9, 12, 10, 12, 11}, 18));
		CALL(cut, UnlockIndexBuffer);
		const DWORD *const across = CALL(joined, GetBufferPointer);
		CHECK(across[0] == ~0u && across[1] == 2 && across[3] == ~0u && across[4] == 5 && across[13] == 13 && across[53] == ~0u);
		CALL(cut, Release);
		CALL(joined, Release);
	}
	CHECK(D3DXTessellateNPatches(square, NULL, 0, FALSE, &cut, NULL) == D3DERR_INVALIDCALL);
	CALL(square, Release);
	/* Sixteen control points, whose heights are half the product of their places. */
	NEED(IDirect3DDevice9_CreateVertexBuffer(device, 16 * 12, 0, 0, D3DPOOL_MANAGED, &points, NULL) == D3D_OK);
	CALL(points, Lock, 0, 0, (void **)&place, 0);
	for (UINT index = 0; index < 16; ++index) {
		const float x = index % 4, y = index / 4;
		*(D3DXVECTOR3 *)&place[index * 3] = (D3DXVECTOR3){x, y, x * y / 2};
	}
	CALL(points, Unlock);
	static const float segments[] = {2, 2, 2, 2};
	CHECK(D3DXRectPatchSize(segments, &face_count, &vertex_count) == D3D_OK && face_count == 8 && vertex_count == 9);
	NEED(D3DXCreateMesh(8, 9, D3DXMESH_MANAGED, elements, device, &cut) == D3D_OK);
	static const float middle[][3] = {{1.5f, 1.5f, 1.125f}, {1.5f, 1.5f, 1.125f}, {1.5f, 1.5f, 1.125f}}, first[][3] = {{0, 0, 0}, {1, 1, 0.5f}, {1, 1, 0.5f}};
	for (D3DBASISTYPE basis = D3DBASIS_BEZIER; basis <= D3DBASIS_INTERPOLATE; ++basis) {
		const D3DRECTPATCH_INFO patch = {0, 0, 4, 4, 4, basis, D3DDEGREE_CUBIC};
		CHECK(D3DXTessellateRectPatch(points, segments, elements, &patch, cut) == D3D_OK);
		CALL(cut, LockVertexBuffer, D3DLOCK_READONLY, (void **)&place);
		CHECK(all_near(place, first[basis], 3) && all_near(&place[12], middle[basis], 3));
		CALL(cut, UnlockVertexBuffer);
	}
	CALL(cut, LockIndexBuffer, D3DLOCK_READONLY, (void **)&indices);
	CHECK(!memcmp(indices, (const WORD[]){0, 1, 3, 1, 4, 3, 3, 4, 6, 4, 7, 6, 1, 2, 4}, 30));
	CALL(cut, UnlockIndexBuffer);
	CALL(cut, Release);
	NEED(D3DXCreateMesh(4, 6, D3DXMESH_MANAGED, elements, device, &cut) == D3D_OK);
	/* Ten points in rows of one to four, as far as they are taken from the same buffer. */
	const D3DTRIPATCH_INFO triangle = {0, 10, D3DBASIS_BEZIER, D3DDEGREE_CUBIC};
	CHECK(D3DXTessellateTriPatch(points, segments, elements, &triangle, cut) == D3D_OK);
	CALL(cut, LockVertexBuffer, D3DLOCK_READONLY, (void **)&place);
	CHECK(all_near(place, (float[]){2, 1, 1}, 3) && all_near(&place[6], (float[]){1, 2, 1}, 3) && all_near(&place[15], (float[]){0, 0, 0}, 3));
	CALL(cut, UnlockVertexBuffer);
	CALL(cut, Release);
	CALL(points, Release);
	/* A letter has as much of a front as of a back, and its sides look away from it. */
	const HDC dc = CreateCompatibleDC(NULL);
	const HFONT font = CreateFontA(12, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, DEFAULT_QUALITY, DEFAULT_PITCH,
		"Arial");
	SelectObject(dc, font);
	CHECK(D3DXCreateTextA(device, dc, " ", 0.001f, 0.4f, &text, NULL, NULL) == D3DERR_INVALIDCALL);
	if (CHECK(D3DXCreateTextW(device, dc, L"B8", 0.001f, 0.5f, &text, &joined, glyphs) == D3D_OK)) {
		float front = 0, back = 0, sides = 0, box = glyphs[0].gmfBlackBoxX * glyphs[0].gmfBlackBoxY + glyphs[1].gmfBlackBoxX * glyphs[1].gmfBlackBoxY;
		CALL(text, LockVertexBuffer, D3DLOCK_READONLY, (void **)&place);
		CALL(text, LockIndexBuffer, D3DLOCK_READONLY, (void **)&indices);
		const DWORD total = CALL(text, GetNumFaces);
		for (DWORD face = 0; face < total; ++face) {
			const D3DXVECTOR3 *const a = (void *)&place[indices[face * 3] * 6], *const b = (void *)&place[indices[face * 3 + 1] * 6], *const c = (void *)&place[indices[face * 3 + 2] * 6];
			D3DXVECTOR3 one, two, across;
			D3DXVec3Subtract(&one, b, a);
			D3DXVec3Subtract(&two, c, a);
			D3DXVec3Cross(&across, &one, &two);
			const float area = D3DXVec3Dot(&across, a + 1) / 2;
			CHECK(area > -0.00001f);
			*(a[1].z > 0.5f ? &back : a[1].z < -0.5f ? &front : &sides) += area;
		}
		CHECK(near_to(front, back) && front > box * 0.3f && front < box * 0.8f && sides > 1);
		CHECK(glyphs[0].gmfCellIncX > 0.4f && glyphs[0].gmfCellIncX < 1 && !glyphs[0].gmfCellIncY);
		CHECK(CALL(joined, GetBufferSize) == total * 12);
		CALL(text, UnlockVertexBuffer);
		CALL(text, UnlockIndexBuffer);
		CALL(joined, Release);
		CHECK(!CALL(text, Release));
	}
	DeleteDC(dc);
	DeleteObject(font);
}

/* ---- scenes and animations ---- */

static char *copied(const char *name)
{
	char *const out = name ? HeapAlloc(GetProcessHeap(), 0, lstrlenA(name) + 1) : NULL;
	return out ? lstrcpyA(out, name) : NULL;
}

static HRESULT WINAPI make_frame(ID3DXAllocateHierarchy *iface, const char *name, D3DXFRAME **out)
{
	*out = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof **out);
	(*out)->Name = copied(name);
	return S_OK;
}

static UINT material_count, effect_count;

static HRESULT WINAPI make_container(ID3DXAllocateHierarchy *iface, const char *name, const D3DXMESHDATA *mesh, const D3DXMATERIAL *materials,
	const D3DXEFFECTINSTANCE *effects_of, DWORD count, const DWORD *adjacency, ID3DXSkinInfo *skin, D3DXMESHCONTAINER **out)
{
	D3DXMESHCONTAINER *const made = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof *made);
	made->Name = copied(name);
	made->MeshData = *mesh;
	CALL(mesh->pMesh, AddRef);
	if ((made->pSkinInfo = skin))
		CALL(skin, AddRef);
	material_count += count;
	effect_count += effects_of && effects_of[count - 1].NumDefaults == 6;
	*out = made;
	return S_OK;
}

static HRESULT WINAPI drop_frame(ID3DXAllocateHierarchy *iface, D3DXFRAME *frame)
{
	HeapFree(GetProcessHeap(), 0, frame->Name);
	HeapFree(GetProcessHeap(), 0, frame);
	return S_OK;
}

static HRESULT WINAPI drop_container(ID3DXAllocateHierarchy *iface, D3DXMESHCONTAINER *container)
{
	CALL(container->MeshData.pMesh, Release);
	if (container->pSkinInfo)
		CALL(container->pSkinInfo, Release);
	HeapFree(GetProcessHeap(), 0, container->Name);
	HeapFree(GetProcessHeap(), 0, container);
	return S_OK;
}

static ID3DXAllocateHierarchyVtbl maker_methods = {make_frame, make_container, drop_frame, drop_container};
static ID3DXAllocateHierarchy maker = {&maker_methods};

static const char scene[] =
	"xof 0303txt 0032\n"
	"Frame Root { FrameTransformMatrix { 1.0,0.0,0.0,0.0, 0.0,1.0,0.0,0.0, 0.0,0.0,1.0,0.0, 5.0,0.0,0.0,1.0;; }\n"
	" Frame Arm { FrameTransformMatrix { 1.0,0.0,0.0,0.0, 0.0,1.0,0.0,0.0, 0.0,0.0,1.0,0.0, 0.0,2.0,0.0,1.0;; } }\n"
	" Mesh Body { 4; 0.0;0.0;0.0;, 1.0;0.0;0.0;, 1.0;1.0;0.0;, 0.0;1.0;0.0;; 2; 3;0,1,2;, 3;0,2,3;;\n"
	"  MeshMaterialList { 2; 2; 0, 1;; Material Red { 1.0;0.0;0.0;1.0;; 8.0; 0.5;0.5;0.5;; 0.0;0.0;0.0;; }\n"
	"   Material { 0.0;0.0;1.0;1.0;; 1.0; 0.0;0.0;0.0;; 0.0;0.0;0.0;; TextureFilename { \"wall.bmp\"; } } }\n"
	"  MeshTextureCoords { 4; 0.0;0.0;, 1.0;0.0;, 1.0;1.0;, 0.0;1.0;; }\n"
	"  XSkinMeshHeader { 2; 3; 2; }\n"
	"  SkinWeights { \"Root\"; 4; 0,1,2,3; 1.0,1.0,0.5,0.0; 1.0,0.0,0.0,0.0, 0.0,1.0,0.0,0.0, 0.0,0.0,1.0,0.0, 0.0,0.0,0.0,1.0;; }\n"
	"  SkinWeights { \"Arm\"; 2; 2,3; 0.5,1.0; 1.0,0.0,0.0,0.0, 0.0,1.0,0.0,0.0, 0.0,0.0,1.0,0.0, 0.0,0.0,0.0,1.0;; } } }\n"
	"AnimationSet Wave { Animation { { Arm } AnimationKey { 2; 2; 0;3;0.0,2.0,0.0;;, 4800;3;4.0,2.0,0.0;;; }\n"
	"  AnimationKey { 0; 2; 0;4;1.0,0.0,0.0,0.0;;, 4800;4;0.0,0.0,0.0,1.0;;; } } }\n"
	"AnimationSet Rest { Animation { { Root } AnimationKey { 1; 1; 0;3;2.0,2.0,2.0;;; } } }\n";

static void look_at_scene(D3DXFRAME *root, ID3DXAnimationController *controller, BOOL again)
{
	ID3DXAnimationSet *set, *playing;
	D3DXTRACK_DESC track;
	NEED(root && root->Name && !lstrcmpA(root->Name, "Root") && root->pFrameFirstChild && root->pMeshContainer);
	D3DXFRAME *const arm = D3DXFrameFind(root, "Arm");
	NEED(arm == root->pFrameFirstChild && near_to(root->TransformationMatrix._41, 5));
	D3DXMESHCONTAINER *const body = root->pMeshContainer;
	CHECK(!lstrcmpA(body->Name, "Body") && CALL(body->MeshData.pMesh, GetNumFaces) == 2 && body->pSkinInfo);
	CHECK(CALL(body->pSkinInfo, GetNumBones) == 2 && !lstrcmpA(CALL(body->pSkinInfo, GetBoneName, 1), "Arm") && CALL(body->pSkinInfo, GetNumBoneInfluences, 0) == 4);
	NEED(controller);
	CHECK(CALL(controller, GetNumAnimationSets) == 2 && CALL(controller, GetMaxNumAnimationOutputs) == 2 && CALL(controller, GetMaxNumTracks) == 2);
	CHECK(CALL(controller, GetMaxNumEvents) == 30 && CALL(controller, GetAnimationSet, 0, &set) == D3D_OK);
	/* The sets come in the order opposite to the file's. */
	CHECK(!lstrcmpA(CALL(set, GetName), again ? "Wave" : "Rest") && CALL(controller, GetTrackAnimationSet, 0, &playing) == D3D_OK && playing == set);
	CALL(playing, Release);
	CALL(set, Release);
	CHECK(CALL(controller, GetTrackDesc, 0, &track) == D3D_OK && track.Enable && near_to(track.Weight, 1) && near_to(track.Speed, 1) && track.Priority == D3DXPRIORITY_LOW);
	NEED(CALL(controller, GetAnimationSetByName, "Wave", &set) == D3D_OK);
	CHECK(near_to((float)CALL(set, GetPeriod), 1) && CALL(set, GetNumAnimations) == 1);
	CHECK(CALL(controller, SetTrackAnimationSet, 0, set) == D3D_OK && CALL(controller, AdvanceTime, 0.5, NULL) == D3D_OK);
	CHECK(SAME(arm->TransformationMatrix, 0, 1, 0, 0, -1, 0, 0, 0, 0, 0, 1, 0, 2, 2, 0, 1) || SAME(arm->TransformationMatrix, 0, -1, 0, 0, 1, 0, 0, 0, 0, 0, 1, 0, 2, 2, 0, 1));
	CALL(set, Release);
}

static void scenes(void)
{
	D3DXFRAME *root = NULL, *second = NULL;
	ID3DXAnimationController *controller = NULL, *other = NULL;
	D3DXMATRIX bones[2];
	ID3DXMesh *skinned;
	D3DXVECTOR3 center;
	float radius, *from, *to;
	static BYTE file[65536];
	DWORD size = 0;
	NEED(D3DXLoadMeshHierarchyFromXInMemory(scene, sizeof scene - 1, D3DXMESH_MANAGED, device, &maker, NULL, &root, &controller) == D3D_OK);
	CHECK(material_count == 2 && effect_count == 1);
	CHECK(D3DXFrameCalculateBoundingSphere(root, &center, &radius) == D3D_OK && center.x > 5.4f && center.x < 5.7f && center.y > 0.4f && center.y < 0.7f && radius > 0.7f && radius < 0.8f);
	CHECK(D3DXFrameNumNamedMatrices(root) == 2);
	/* Before the animations have moved anything, so that what is saved is what was loaded. */
	CHECK(D3DXSaveMeshHierarchyToFileA("d3dx9-client.x", D3DXF_FILEFORMAT_TEXT, root, controller, NULL) == D3D_OK);
	look_at_scene(root, controller, FALSE);
	if (root && root->pMeshContainer && root->pMeshContainer->pSkinInfo) {
		ID3DXMesh *const body = root->pMeshContainer->MeshData.pMesh;
		D3DXMatrixTranslation(&bones[0], 0, 0, 1);
		D3DXMatrixTranslation(&bones[1], 0, 0, 3);
		const DWORD fvf = CALL(body, GetFVF);
		if (CHECK(CALL(body, CloneMeshFVF, D3DXMESH_MANAGED, fvf, device, &skinned) == D3D_OK)) {
			const DWORD stride = CALL(body, GetNumBytesPerVertex);
			CALL(body, LockVertexBuffer, D3DLOCK_READONLY, (void **)&from);
			CALL(skinned, LockVertexBuffer, 0, (void **)&to);
			CHECK(CALL(root->pMeshContainer->pSkinInfo, UpdateSkinnedMesh, bones, NULL, from, to) == D3D_OK);
			UINT found = 0;
			for (DWORD index = 0; index < CALL(body, GetNumVertices); ++index) {
				const float *const before = (const float *)((const BYTE *)from + index * stride), *const after = (const float *)((const BYTE *)to + index * stride);
				/* The two corners that are not shared have copies, which a skin may leave where they are. */
				found += near_to(after[2], before[1] < 0.5f ? 1 : before[0] > 0.5f ? 2 : 3);
			}
			CHECK(found >= 4);
			CALL(body, UnlockVertexBuffer);
			CALL(skinned, UnlockVertexBuffer);
			CALL(skinned, Release);
		}
	}
	const HANDLE saved = CreateFileA("d3dx9-client.x", GENERIC_READ, 0, NULL, OPEN_EXISTING, 0, NULL);
	if (CHECK(saved != INVALID_HANDLE_VALUE)) {
		CHECK(ReadFile(saved, file, sizeof file, &size, NULL) && size > 500 && !memcmp(file, "xof 0303txt 0032", 16));
		CloseHandle(saved);
		DeleteFileA("d3dx9-client.x");
		CHECK(D3DXLoadMeshHierarchyFromXInMemory(file, size, D3DXMESH_MANAGED, device, &maker, NULL, &second, &other) == D3D_OK);
		look_at_scene(second, other, TRUE);
	}
	if (other)
		CHECK(!CALL(other, Release));
	if (second)
		CHECK(D3DXFrameDestroy(second, &maker) == D3D_OK);
	if (controller)
		CHECK(!CALL(controller, Release));
	CHECK(D3DXFrameDestroy(root, &maker) == D3D_OK);
	CHECK(FAILED(D3DXLoadMeshHierarchyFromXInMemory("xof 0303txt 0032\nFrame {", 25, 0, device, &maker, NULL, &root, NULL)));
}

static UINT called_track, called_count;
static void *called_data;

static HRESULT WINAPI key_reached(ID3DXAnimationCallbackHandler *iface, UINT track, void *data)
{
	called_track = track;
	called_data = data;
	++called_count;
	return S_OK;
}

static ID3DXAnimationCallbackHandlerVtbl handler_methods = {key_reached};
static ID3DXAnimationCallbackHandler handler = {&handler_methods};

static void animations(void)
{
	static const D3DXKEY_VECTOR3 moves[] = {{0, {0, 0, 0}}, {10, {10, 0, 0}}}, away[] = {{0, {0, 8, 0}}, {10, {0, 8, 0}}};
	static const D3DXKEY_CALLBACK callbacks[] = {{5, (void *)5}};
	ID3DXKeyframedAnimationSet *first, *second;
	ID3DXCompressedAnimationSet *small;
	ID3DXAnimationController *controller = NULL, *clone;
	D3DXVECTOR3 scale, move, place = {-1, -1, -1};
	D3DXQUATERNION turn;
	D3DXMATRIX whole;
	D3DXTRACK_DESC track;
	D3DXEVENT_DESC event;
	ID3DXBuffer *packed = NULL;
	DWORD place_of = 9;
	UINT index = 9;
	NEED(D3DXCreateKeyframedAnimationSet("first", 10, D3DXPLAY_LOOP, 1, 1, callbacks, &first) == D3D_OK);
	NEED(D3DXCreateKeyframedAnimationSet("second", 10, D3DXPLAY_ONCE, 1, 0, NULL, &second) == D3D_OK);
	CHECK(CALL(first, RegisterAnimationSRTKeys, "bone", 0, 0, 2, NULL, NULL, moves, &place_of) == D3D_OK && !place_of);
	CHECK(CALL(first, RegisterAnimationSRTKeys, "bone", 0, 0, 2, NULL, NULL, moves, NULL) == D3DERR_INVALIDCALL);
	CHECK(CALL(second, RegisterAnimationSRTKeys, "bone", 0, 0, 2, NULL, NULL, away, NULL) == D3D_OK);
	CHECK(near_to((float)CALL(first, GetPeriod), 1) && near_to((float)CALL(first, GetPeriodicPosition, 2.25), 0.25f) && near_to((float)CALL(second, GetPeriodicPosition, 2.25), 1));
	CHECK(CALL(first, GetSRT, 0.25, 0, &scale, &turn, &move) == D3D_OK && SAME(scale, 1, 1, 1) && SAME(turn, 0, 0, 0, 1) && SAME(move, 2.5f, 0, 0));
	CHECK(CALL(first, GetAnimationIndexByName, "none", &index) == D3DERR_NOTFOUND);
	if (CHECK(CALL(first, Compress, D3DXCOMPRESSION_DEFAULT, 0, NULL, &packed) == D3D_OK)) {
		CHECK(D3DXCreateCompressedAnimationSet("small", 10, D3DXPLAY_LOOP, packed, 0, NULL, &small) == D3D_OK);
		CHECK(CALL(small, GetSRT, 0.25, 0, &scale, &turn, &move) == D3D_OK && move.x > 2.4f && move.x < 2.6f && near_to((float)CALL(small, GetPeriod), 1));
		CALL(small, Release);
		CALL(packed, Release);
	}
	NEED(D3DXCreateAnimationController(1, 2, 2, 4, &controller) == D3D_OK && controller);
	CHECK(CALL(controller, RegisterAnimationOutput, "bone", &whole, NULL, NULL, &place) == D3D_OK);
	CHECK(CALL(controller, SetTrackAnimationSet, 0, (ID3DXAnimationSet *)first) == D3DERR_INVALIDCALL);
	CHECK(CALL(controller, RegisterAnimationSet, (ID3DXAnimationSet *)first) == D3D_OK && CALL(controller, RegisterAnimationSet, (ID3DXAnimationSet *)second) == D3D_OK);
	CHECK(CALL(controller, SetTrackAnimationSet, 0, (ID3DXAnimationSet *)first) == D3D_OK && CALL(controller, SetTrackAnimationSet, 1, (ID3DXAnimationSet *)second) == D3D_OK);
	CHECK(CALL(controller, GetTrackDesc, 0, &track) == D3D_OK && !track.Enable && !track.Weight && !track.Speed && !track.Position);
	track = (D3DXTRACK_DESC){D3DXPRIORITY_LOW, 1, 1, 0, TRUE};
	CHECK(CALL(controller, SetTrackDesc, 0, &track) == D3D_OK && CALL(controller, AdvanceTime, 0.25, &handler) == D3D_OK && SAME(place, 2.5f, 0, 0) && !called_count);
	CHECK(CALL(controller, AdvanceTime, 0.35, &handler) == D3D_OK && SAME(place, 6, 0, 0) && !called_count);
	CHECK(CALL(controller, AdvanceTime, 0, &handler) == D3D_OK && called_count == 1 && !called_track && called_data == (void *)5);
	/* Two tracks of one priority by their weights, and of both by the blend between them. */
	track.Weight = 3;
	CHECK(CALL(controller, SetTrackDesc, 1, &track) == D3D_OK && CALL(controller, AdvanceTime, 0, NULL) == D3D_OK && SAME(place, 1.5f, 6, 0));
	CHECK(CALL(controller, SetTrackPriority, 1, D3DXPRIORITY_HIGH) == D3D_OK && CALL(controller, SetPriorityBlend, 0.25f) == D3D_OK);
	CHECK(CALL(controller, AdvanceTime, 0, NULL) == D3D_OK && SAME(place, 4.5f, 2, 0) && near_to(CALL(controller, GetPriorityBlend), 0.25f));
	CHECK(CALL(controller, SetTrackEnable, 1, FALSE) == D3D_OK && CALL(controller, ResetTime) == D3D_OK && !CALL(controller, GetTime));
	/* A speed that falls to nothing in a second, from half a second on. */
	const D3DXEVENTHANDLE slower = CALL(controller, KeyTrackSpeed, 0, 0, 0.5, 1, D3DXTRANSITION_LINEAR);
	CHECK(slower && CALL(controller, ValidateEvent, slower) == D3D_OK && CALL(controller, GetUpcomingTrackEvent, 0, 0) == slower);
	CHECK(CALL(controller, GetEventDesc, slower, &event) == D3D_OK && event.Type == D3DXEVENT_TRACKSPEED && near_to((float)event.StartTime, 0.5f));
	CHECK(CALL(controller, SetTrackPosition, 0, 0) == D3D_OK && CALL(controller, AdvanceTime, 1, NULL) == D3D_OK && SAME(place, 8.75f, 0, 0));
	CHECK(CALL(controller, GetCurrentTrackEvent, 0, D3DXEVENT_TRACKSPEED) == slower && CALL(controller, GetTrackDesc, 0, &track) == D3D_OK && near_to(track.Speed, 0.5f));
	CHECK(CALL(controller, CloneAnimationController, 1, 2, 2, 4, &clone) == D3D_OK && CALL(clone, GetNumAnimationSets) == 2);
	CALL(clone, Release);
	CHECK(CALL(controller, AdvanceTime, 5, NULL) == D3D_OK && SAME(place, 0, 0, 0) && CALL(controller, ValidateEvent, slower) == E_FAIL);
	CHECK(CALL(controller, UnregisterAnimationSet, (ID3DXAnimationSet *)second) == D3D_OK && CALL(controller, GetNumAnimationSets) == 1);
	CHECK(!CALL(controller, Release) && !CALL(first, Release) && !CALL(second, Release));
}

#ifdef __i386__
#define ENTRY __attribute__((force_align_arg_pointer))
#else
#define ENTRY
#endif

/* Where a crash happened, counted from the start of its module. */
static LONG WINAPI crashed(EXCEPTION_POINTERS *what)
{
	char name[MAX_PATH] = "", text[MAX_PATH + 64];
	HMODULE module = NULL;
	BYTE *const at = what->ExceptionRecord->ExceptionAddress;
	GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (const char *)at, &module);
	GetModuleFileNameA(module, name, sizeof name);
	wsprintfA(text, "FAIL: exception %x at %x of %s\r\n", what->ExceptionRecord->ExceptionCode, (UINT)(at - (BYTE *)module), name);
	say(text);
	return EXCEPTION_CONTINUE_SEARCH;
}

ENTRY void raven_entry(void)
{
	static const struct {
		const char *name;
		void (*run)(void);
	} parts[] = {{"mathematics", mathematics}, {"pictures", pictures}, {"shaders", shaders}, {"effects", effects}, {"drawing", drawing}, {"meshes", meshes},
		{"surfaces", surfaces}, {"scenes", scenes}, {"animations", animations}};
	char text[96];
	SetUnhandledExceptionFilter(crashed);
	IDirect3D9 *const direct3d = Direct3DCreate9(D3D_SDK_VERSION);
	const HWND window = CreateWindowA("static", "", WS_POPUP, 0, 0, 64, 64, NULL, NULL, NULL, NULL);
	D3DPRESENT_PARAMETERS mode = {.BackBufferWidth = 64, .BackBufferHeight = 64, .BackBufferFormat = D3DFMT_X8R8G8B8, .BackBufferCount = 1,
		.SwapEffect = D3DSWAPEFFECT_DISCARD, .hDeviceWindow = window, .Windowed = TRUE};
	if (CHECK(direct3d) && CHECK(IDirect3D9_CreateDevice(direct3d, D3DADAPTER_DEFAULT, D3DDEVTYPE_HAL, window, D3DCREATE_SOFTWARE_VERTEXPROCESSING | D3DCREATE_FPU_PRESERVE,
		&mode, &device) == D3D_OK))
		for (UINT index = 0; index < COUNT(parts); ++index) {
			const int before = failures, done = checks;
			parts[index].run();
			wsprintfA(text, "%s: %d checks, %d not as expected\r\n", parts[index].name, checks - done, failures - before);
			say(text);
		}
	wsprintfA(text, failures ? "FAIL: %d of %d\r\n" : "%d checks passed\r\n", failures ? failures : checks, checks);
	say(text);
	ExitProcess(failures != 0);
}
