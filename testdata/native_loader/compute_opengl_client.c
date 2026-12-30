/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Buffers, textures and renderbuffers of OpenGL shared with OpenCL: the device that draws, a context over the program's, and the bytes on
 * their way there and back, with the program's context current and without. Returns the line of the first check that failed, or NO_OPENCL
 * without a platform. */
#include <windows.h>
#include <GL/gl.h>
#include <GL/glext.h>

#define CHECK(condition) do { if (!(condition)) return __LINE__; } while (0)
enum { NO_OPENCL = 77777, WIDTH = 21, HEIGHT = 13 };

typedef void *object;
typedef int (WINAPI *list_platforms)(UINT, object *, UINT *);
typedef int (WINAPI *ask)(object, UINT, SIZE_T, void *, SIZE_T *);
typedef int (WINAPI *ask_context)(const INT_PTR *, UINT, SIZE_T, void *, SIZE_T *);
typedef object (WINAPI *make_context)(const INT_PTR *, UINT, const object *, void *, void *, int *);
typedef object (WINAPI *make_queue)(object, object, ULONGLONG, int *);
typedef int (WINAPI *move)(object, object, UINT, SIZE_T, SIZE_T, void *, UINT, const object *, object *);
typedef int (WINAPI *move_image)(object, object, UINT, const SIZE_T *, const SIZE_T *, SIZE_T, SIZE_T, void *, UINT, const object *, object *);
typedef int (WINAPI *on_one)(object);
typedef void *(WINAPI *by_name)(object, const char *);
typedef object (WINAPI *share_buffer)(object, ULONGLONG, UINT, int *);
typedef object (WINAPI *share_texture)(object, ULONGLONG, UINT, int, UINT, int *);
typedef int (WINAPI *what_object)(object, UINT *, UINT *);
typedef int (WINAPI *pass)(object, UINT, const object *, UINT, const object *, object *);

static HMODULE library;
static object platform, device, context, queue;
static HDC dc;
static HGLRC drawing;
static DWORD pixels[HEIGHT][WIDTH], seen[HEIGHT][WIDTH];
static const SIZE_T origin[3], region[3] = {WIDTH, HEIGHT, 1};
#define call(type, name) ((type)(void *)GetProcAddress(library, #name))

static int open_all(void)
{
	INT_PTR properties[7] = {0x1084, 0, 0x2008, 0, 0x200b, 0, 0};
	ask_context about;
	object found[8];
	SIZE_T size = 0;
	UINT count = 0;
	int error = 1;
	CHECK((library = LoadLibraryW(L"opencl.dll")));
	if (call(list_platforms, clGetPlatformIDs)(1, &platform, &count) || !count)
		return NO_OPENCL;
	CHECK((about = (ask_context)call(by_name, clGetExtensionFunctionAddressForPlatform)(platform, "clGetGLContextInfoKHR")));
	CHECK(about(properties, 0x2007, sizeof found, found, &size) == -1000);
	properties[1] = (INT_PTR)platform;
	properties[3] = (INT_PTR)drawing;
	properties[5] = (INT_PTR)dc;
	CHECK(!about(properties, 0x2006, sizeof device, &device, &size) && size == sizeof device);
	CHECK(!about(properties, 0x2007, sizeof found, found, &size) && size >= sizeof device && found[0] == device);
	CHECK((context = call(make_context, clCreateContext)(properties, 1, &device, NULL, NULL, &error)) && !error);
	CHECK((queue = call(make_queue, clCreateCommandQueue)(context, device, 0, &error)) && !error);
	return 0;
}
