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
