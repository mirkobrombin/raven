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

static int check_buffer(void)
{
	D3D11_BUFFER_DESC about = {64 * 4, D3D11_USAGE_DEFAULT, D3D11_BIND_VERTEX_BUFFER};
	const share_buffer make = extension(share_buffer, clCreateFromD3D11BufferKHR);
	UINT values[64], back[64], index, kind = 0;
	D3D11_SUBRESOURCE_DATA from = {values};
	D3D11_MAPPED_SUBRESOURCE mapped;
	ID3D11Buffer *buffer, *copy;
	void *resource = NULL;
	object shared, plain, event = NULL;
	SIZE_T size = 0;
	ULONG held;
	int error = 1;
	for (index = 0; index < 64; ++index)
		values[index] = index * 3 + 1;
	CHECK(SUCCEEDED(ID3D11Device_CreateBuffer(direct, &about, &from, &buffer)));
	held = references(buffer);
	CHECK((shared = make(context, 1, buffer, &error)) && !error);
	CHECK(!make(context, 1, buffer, &error) && error == -1007);
	CHECK(!make(context, 8, buffer, &error) && error == -30);
	CHECK(!call(ask, clGetMemObjectInfo)(shared, 0x1102, sizeof size, &size, NULL) && size == sizeof values);
	CHECK(!call(ask, clGetMemObjectInfo)(shared, 0x401e, sizeof resource, &resource, NULL) && resource == buffer);
	CHECK(release(queue, 1, &shared, 0, NULL, NULL) == -1009);
	CHECK(!acquire(queue, 1, &shared, 0, NULL, &event) && event);
	CHECK(!call(ask, clGetEventInfo)(event, 0x11d1, sizeof kind, &kind, NULL) && kind == 0x4020);
	call(on_one, clReleaseEvent)(event);
	CHECK(acquire(queue, 1, &shared, 0, NULL, NULL) == -1008);
	CHECK(!call(move, clEnqueueReadBuffer)(queue, shared, 1, 0, sizeof back, back, 0, NULL, NULL));
	for (index = 0; index < 64; ++index)
		CHECK(back[index] == values[index]);
	for (index = 0; index < 64; ++index)
		back[index] = 1000 - index;
	CHECK(!call(move, clEnqueueWriteBuffer)(queue, shared, 0, 0, sizeof back, back, 0, NULL, NULL));
	CHECK(!release(queue, 1, &shared, 0, NULL, NULL));
	about.Usage = D3D11_USAGE_STAGING;
	about.BindFlags = 0;
	about.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
	CHECK(SUCCEEDED(ID3D11Device_CreateBuffer(direct, &about, NULL, &copy)));
	ID3D11DeviceContext_CopyResource(immediate, (ID3D11Resource *)copy, (ID3D11Resource *)buffer);
	CHECK(SUCCEEDED(ID3D11DeviceContext_Map(immediate, (ID3D11Resource *)copy, 0, D3D11_MAP_READ, 0, &mapped)));
	for (index = 0; index < 64; ++index)
		CHECK(((const UINT *)mapped.pData)[index] == 1000 - index);
	ID3D11DeviceContext_Unmap(immediate, (ID3D11Resource *)copy, 0);
	ID3D11Buffer_Release(copy);
	CHECK((plain = call(make_buffer, clCreateBuffer)(context, 1, 64, NULL, &error)) && !error);
	CHECK(acquire(queue, 1, &plain, 0, NULL, NULL) == -38 && !acquire(queue, 0, NULL, 0, NULL, NULL));
	CHECK(call(ask, clGetMemObjectInfo)(plain, 0x401e, sizeof resource, &resource, NULL) == -1007);
	call(on_one, clReleaseMemObject)(plain);
	/* Its last reference gives the resource back. */
	CHECK(!call(on_one, clRetainMemObject)(shared) && !call(on_one, clReleaseMemObject)(shared) && references(buffer) > held);
	CHECK(!call(on_one, clReleaseMemObject)(shared) && references(buffer) == held);
	about.Usage = D3D11_USAGE_IMMUTABLE;
	about.BindFlags = D3D11_BIND_VERTEX_BUFFER;
	about.CPUAccessFlags = 0;
	CHECK(SUCCEEDED(ID3D11Device_CreateBuffer(direct, &about, &from, &copy)));
	CHECK(!make(context, 1, copy, &error) && error == -1007);
	ID3D11Buffer_Release(copy);
	ID3D11Buffer_Release(buffer);
	return 0;
}

/* The second level of a picture, there and back. */
static int check_texture(void)
{
	D3D11_TEXTURE2D_DESC about = {WIDTH * 2, HEIGHT * 2, 2, 1, DXGI_FORMAT_R8G8B8A8_UNORM, {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_SHADER_RESOURCE};
	const share_texture make = extension(share_texture, clCreateFromD3D11Texture2DKHR);
	const SIZE_T origin[3] = {0, 0, 0}, region[3] = {WIDTH, HEIGHT, 1};
	D3D11_MAPPED_SUBRESOURCE mapped;
	ID3D11Texture2D *texture, *copy;
	SIZE_T width = 0;
	object shared;
	UINT index, row, part = 0;
	int error = 1;
	for (index = 0; index < sizeof pixels; ++index)
		pixels[index] = (BYTE)(index * 7);
	CHECK(SUCCEEDED(ID3D11Device_CreateTexture2D(direct, &about, NULL, &texture)));
	ID3D11DeviceContext_UpdateSubresource(immediate, (ID3D11Resource *)texture, 1, NULL, pixels, WIDTH * 4, 0);
	CHECK(!make(context, 1, texture, 2, &error) && error == -30);
	CHECK((shared = make(context, 1, texture, 1, &error)) && !error);
	CHECK(!call(ask, clGetImageInfo)(shared, 0x1114, sizeof width, &width, NULL) && width == WIDTH);
	CHECK(!call(ask, clGetImageInfo)(shared, 0x401f, sizeof part, &part, NULL) && part == 1);
	CHECK(!acquire(queue, 1, &shared, 0, NULL, NULL));
	CHECK(!call(move_image, clEnqueueReadImage)(queue, shared, 1, origin, region, 0, 0, seen, 0, NULL, NULL));
	for (index = 0; index < sizeof seen; ++index)
		CHECK(seen[index] == pixels[index]);
	for (index = 0; index < sizeof seen; ++index)
		seen[index] = (BYTE)(255 - index * 5);
	CHECK(!call(move_image, clEnqueueWriteImage)(queue, shared, 1, origin, region, 0, 0, seen, 0, NULL, NULL));
	CHECK(!release(queue, 1, &shared, 0, NULL, NULL));
	about.Usage = D3D11_USAGE_STAGING;
	about.BindFlags = 0;
	about.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
	CHECK(SUCCEEDED(ID3D11Device_CreateTexture2D(direct, &about, NULL, &copy)));
	ID3D11DeviceContext_CopyResource(immediate, (ID3D11Resource *)copy, (ID3D11Resource *)texture);
	CHECK(SUCCEEDED(ID3D11DeviceContext_Map(immediate, (ID3D11Resource *)copy, 1, D3D11_MAP_READ, 0, &mapped)));
	for (row = 0; row < HEIGHT; ++row)
		for (index = 0; index < WIDTH * 4; ++index)
			CHECK(((const BYTE *)mapped.pData)[row * mapped.RowPitch + index] == seen[row * WIDTH * 4 + index]);
	ID3D11DeviceContext_Unmap(immediate, (ID3D11Resource *)copy, 1);
	CHECK(!call(on_one, clReleaseMemObject)(shared));
	ID3D11Texture2D_Release(copy);
	ID3D11Texture2D_Release(texture);
	/* A format with no image for it. */
	about.Usage = D3D11_USAGE_DEFAULT;
	about.CPUAccessFlags = 0;
	about.BindFlags = D3D11_BIND_SHADER_RESOURCE;
	about.Format = DXGI_FORMAT_R10G10B10A2_UNORM;
	CHECK(SUCCEEDED(ID3D11Device_CreateTexture2D(direct, &about, NULL, &texture)));
	CHECK(!make(context, 1, texture, 0, &error) && error == -39);
	ID3D11Texture2D_Release(texture);
	return 0;
}

/* A context that names no device of Direct3D shares nothing. */
static int check_plain_context(void)
{
	const D3D11_BUFFER_DESC about = {64, D3D11_USAGE_DEFAULT, D3D11_BIND_VERTEX_BUFFER};
	const ULONG held = references(direct);
	ID3D11Buffer *buffer;
	object plain;
	int error = 1;
	CHECK((plain = call(make_context, clCreateContext)(NULL, 1, &device, NULL, NULL, &error)) && !error);
	CHECK(SUCCEEDED(ID3D11Device_CreateBuffer(direct, &about, NULL, &buffer)));
	CHECK(!extension(share_buffer, clCreateFromD3D11BufferKHR)(plain, 1, buffer, &error) && error == -34);
	ID3D11Buffer_Release(buffer);
	call(on_one, clReleaseContext)(plain);
	CHECK(!call(on_one, clReleaseCommandQueue)(queue) && !call(on_one, clReleaseContext)(context) && references(direct) < held);
	return 0;
}

int raven_entry(void)
{
	int failed = open_all();
	if (!failed)
		failed = check_buffer();
	if (!failed)
		failed = check_texture();
	return failed ? failed : check_plain_context();
}
