/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Buffers and textures of Direct3D 11 shared with OpenCL: the devices an adapter is, a context over a device, the bytes on their way there
 * and back, and the errors of objects used out of turn. Returns the line of the first check that failed, or NO_OPENCL without a platform. */
#define COBJMACROS
#define CINTERFACE
#define INITGUID
#include <windows.h>
#include <d3d10.h>
#include <d3d11.h>

#define CHECK(condition) do { if (!(condition)) return __LINE__; } while (0)
enum { NO_OPENCL = 77777, WIDTH = 33, HEIGHT = 17 };

typedef void *object;
typedef int (WINAPI *list_platforms)(UINT, object *, UINT *);
typedef int (WINAPI *list_devices)(object, ULONGLONG, UINT, object *, UINT *);
typedef int (WINAPI *ask)(object, UINT, SIZE_T, void *, SIZE_T *);
typedef object (WINAPI *make_context)(const INT_PTR *, UINT, const object *, void *, void *, int *);
typedef object (WINAPI *make_queue)(object, object, ULONGLONG, int *);
typedef object (WINAPI *make_buffer)(object, ULONGLONG, SIZE_T, void *, int *);
typedef int (WINAPI *move)(object, object, UINT, SIZE_T, SIZE_T, void *, UINT, const object *, object *);
typedef int (WINAPI *move_image)(object, object, UINT, const SIZE_T *, const SIZE_T *, SIZE_T, SIZE_T, void *, UINT, const object *, object *);
typedef int (WINAPI *on_one)(object);
typedef void *(WINAPI *by_name)(object, const char *);
typedef int (WINAPI *devices_of)(object, UINT, void *, UINT, UINT, object *, UINT *);
typedef object (WINAPI *share_buffer)(object, ULONGLONG, void *, int *);
typedef object (WINAPI *share_texture)(object, ULONGLONG, void *, UINT, int *);
typedef int (WINAPI *pass)(object, UINT, const object *, UINT, const object *, object *);

static HMODULE library;
static object platform, device, context, queue;
static ID3D11Device *direct;
static ID3D11DeviceContext *immediate;
static pass acquire, release;
static BYTE pixels[WIDTH * HEIGHT * 4], seen[WIDTH * HEIGHT * 4];
#define call(type, name) ((type)(void *)GetProcAddress(library, #name))
#define extension(type, name) ((type)call(by_name, clGetExtensionFunctionAddressForPlatform)(platform, #name))

static BOOL holds(const char *text, const char *part)
{
	const int length = lstrlenA(part);
	for (; *text; ++text)
		if (CompareStringA(LOCALE_INVARIANT, 0, text, min(length, lstrlenA(text)), part, length) == CSTR_EQUAL)
			return TRUE;
	return FALSE;
}

static ULONG references(void *of)
{
	IUnknown_AddRef((IUnknown *)of);
	return IUnknown_Release((IUnknown *)of);
}

static int open_all(void)
{
	static char text[16384];
	INT_PTR properties[5] = {0x1084, 0, 0x401d, 0, 0}, told[8] = {0};
	IDXGIDevice *dxgi;
	IDXGIAdapter *adapter;
	object found[8];
	UINT count = 0, tens = 0, prefers = 7;
	SIZE_T size = 0;
	int error = 1;
	CHECK((library = LoadLibraryW(L"opencl.dll")));
	if (call(list_platforms, clGetPlatformIDs)(1, &platform, &count) || !count)
		return NO_OPENCL;
	CHECK(!call(ask, clGetPlatformInfo)(platform, 0x904, sizeof text, text, NULL) && holds(text, "cl_khr_d3d11_sharing"));
	CHECK(SUCCEEDED(D3D11CreateDevice(NULL, D3D_DRIVER_TYPE_HARDWARE, NULL, 0, NULL, 0, D3D11_SDK_VERSION, &direct, NULL, &immediate)));
	CHECK(extension(devices_of, clGetDeviceIDsFromD3D11KHR) && extension(devices_of, clGetDeviceIDsFromD3D10KHR));
	CHECK(!extension(devices_of, clGetDeviceIDsFromD3D11KHR)(platform, 0x4019, direct, 0x401b, ARRAYSIZE(found), found, &count) && count);
	device = found[0];
	CHECK(!call(ask, clGetDeviceInfo)(device, 0x1030, sizeof text, text, NULL) && holds(text, "cl_khr_d3d10_sharing"));
	CHECK(extension(devices_of, clGetDeviceIDsFromD3D11KHR)(platform, 0x4010, direct, 0x401b, 1, found, NULL) == -30);
	/* The adapter itself, asked for by the older version. */
	CHECK(SUCCEEDED(ID3D11Device_QueryInterface(direct, &IID_IDXGIDevice, (void **)&dxgi)) && SUCCEEDED(IDXGIDevice_GetAdapter(dxgi, &adapter)));
	CHECK(!extension(devices_of, clGetDeviceIDsFromD3D10KHR)(platform, 0x4011, adapter, 0x4012, 0, NULL, &tens) && tens == count);
	IDXGIAdapter_Release(adapter);
	IDXGIDevice_Release(dxgi);
	properties[1] = (INT_PTR)platform;
	properties[3] = (INT_PTR)direct;
	CHECK((context = call(make_context, clCreateContext)(properties, 1, &device, NULL, NULL, &error)) && !error);
	CHECK(!call(ask, clGetContextInfo)(context, 0x1082, sizeof told, told, &size) && size == sizeof properties);
	CHECK(told[1] == properties[1] && told[2] == 0x401d && told[3] == (INT_PTR)direct && !told[4]);
	CHECK(!call(ask, clGetContextInfo)(context, 0x402d, sizeof prefers, &prefers, NULL) && !prefers);
	CHECK((queue = call(make_queue, clCreateCommandQueue)(context, device, 0, &error)) && !error);
	acquire = extension(pass, clEnqueueAcquireD3D11ObjectsKHR);
	release = extension(pass, clEnqueueReleaseD3D11ObjectsKHR);
	CHECK(acquire && release);
	return 0;
}
