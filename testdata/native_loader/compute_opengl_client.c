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

static int check_buffer(void)
{
	const PFNGLGENBUFFERSPROC make_buffers = (PFNGLGENBUFFERSPROC)wglGetProcAddress("glGenBuffers");
	const PFNGLBINDBUFFERPROC bind_buffer = (PFNGLBINDBUFFERPROC)wglGetProcAddress("glBindBuffer");
	const PFNGLBUFFERDATAPROC fill_buffer = (PFNGLBUFFERDATAPROC)wglGetProcAddress("glBufferData");
	const PFNGLGETBUFFERSUBDATAPROC read_buffer = (PFNGLGETBUFFERSUBDATAPROC)wglGetProcAddress("glGetBufferSubData");
	const pass acquire = call(pass, clEnqueueAcquireGLObjects), release = call(pass, clEnqueueReleaseGLObjects);
	UINT values[32], back[32], index, kind = 0, named = 0;
	GLuint name = 0;
	GLint bound = 7;
	object shared, event = NULL;
	SIZE_T size = 0;
	int error = 1;
	for (index = 0; index < 32; ++index)
		values[index] = index * 5 + 2;
	make_buffers(1, &name);
	CHECK(!call(share_buffer, clCreateFromGLBuffer)(context, 1, name, &error) && error == -60);
	bind_buffer(GL_ARRAY_BUFFER, name);
	fill_buffer(GL_ARRAY_BUFFER, sizeof values, values, GL_STATIC_DRAW);
	bind_buffer(GL_ARRAY_BUFFER, 0);
	CHECK((shared = call(share_buffer, clCreateFromGLBuffer)(context, 1, name, &error)) && !error);
	CHECK(!call(ask, clGetMemObjectInfo)(shared, 0x1102, sizeof size, &size, NULL) && size == sizeof values);
	CHECK(!call(what_object, clGetGLObjectInfo)(shared, &kind, &named) && kind == 0x2000 && named == name);
	CHECK(!acquire(queue, 1, &shared, 0, NULL, &event) && event);
	CHECK(!call(ask, clGetEventInfo)(event, 0x11d1, sizeof kind, &kind, NULL) && kind == 0x11ff);
	call(on_one, clReleaseEvent)(event);
	CHECK(!call(move, clEnqueueReadBuffer)(queue, shared, 1, 0, sizeof back, back, 0, NULL, NULL));
	for (index = 0; index < 32; ++index)
		CHECK(back[index] == values[index]);
	for (index = 0; index < 32; ++index)
		back[index] = 900 - index;
	CHECK(!call(move, clEnqueueWriteBuffer)(queue, shared, 1, 0, sizeof back, back, 0, NULL, NULL));
	CHECK(!release(queue, 1, &shared, 0, NULL, NULL));
	glGetIntegerv(GL_ARRAY_BUFFER_BINDING, &bound);
	CHECK(!bound);
	bind_buffer(GL_ARRAY_BUFFER, name);
	read_buffer(GL_ARRAY_BUFFER, 0, sizeof values, values);
	for (index = 0; index < 32; ++index)
		CHECK(values[index] == 900 - index);
	CHECK(!call(on_one, clReleaseMemObject)(shared));
	return 0;
}
