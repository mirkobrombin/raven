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
