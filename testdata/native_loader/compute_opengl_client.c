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

/* Level 1 of a texture, or a renderbuffer filled by clearing it. */
static int check_picture(BOOL render, BOOL current)
{
	const PFNGLGENFRAMEBUFFERSPROC make_frames = (PFNGLGENFRAMEBUFFERSPROC)wglGetProcAddress("glGenFramebuffers");
	const PFNGLBINDFRAMEBUFFERPROC bind_frame = (PFNGLBINDFRAMEBUFFERPROC)wglGetProcAddress("glBindFramebuffer");
	const PFNGLFRAMEBUFFERTEXTURE2DPROC frame_texture = (PFNGLFRAMEBUFFERTEXTURE2DPROC)wglGetProcAddress("glFramebufferTexture2D");
	const PFNGLFRAMEBUFFERRENDERBUFFERPROC frame_render = (PFNGLFRAMEBUFFERRENDERBUFFERPROC)wglGetProcAddress("glFramebufferRenderbuffer");
	const PFNGLGENRENDERBUFFERSPROC make_renders = (PFNGLGENRENDERBUFFERSPROC)wglGetProcAddress("glGenRenderbuffers");
	const PFNGLBINDRENDERBUFFERPROC bind_render = (PFNGLBINDRENDERBUFFERPROC)wglGetProcAddress("glBindRenderbuffer");
	const PFNGLRENDERBUFFERSTORAGEPROC store_render = (PFNGLRENDERBUFFERSTORAGEPROC)wglGetProcAddress("glRenderbufferStorage");
	const pass acquire = call(pass, clEnqueueAcquireGLObjects), release = call(pass, clEnqueueReleaseGLObjects);
	GLuint name = 0, frame = 0;
	object shared;
	UINT x, y;
	int error = 1;
	for (y = 0; y < HEIGHT; ++y)
		for (x = 0; x < WIDTH; ++x)
			pixels[y][x] = render ? 0xff00ff00 : 0xff000000 | x * 3 | y << 8;
	make_frames(1, &frame);
	bind_frame(GL_FRAMEBUFFER, frame);
	if (render) {
		make_renders(1, &name);
		bind_render(GL_RENDERBUFFER, name);
		store_render(GL_RENDERBUFFER, GL_RGBA8, WIDTH, HEIGHT);
		frame_render(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, name);
		glClearColor(0, 1, 0, 1);
		glClear(GL_COLOR_BUFFER_BIT);
	} else {
		glGenTextures(1, &name);
		glBindTexture(GL_TEXTURE_2D, name);
		glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, WIDTH * 2, HEIGHT * 2, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
		glTexImage2D(GL_TEXTURE_2D, 1, GL_RGBA8, WIDTH, HEIGHT, 0, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
		glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 1);
		frame_texture(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, name, 1);
	}
	if (!current)
		wglMakeCurrent(NULL, NULL);
	shared = render ? call(share_buffer, clCreateFromGLRenderbuffer)(context, 1, name, &error) :
		call(share_texture, clCreateFromGLTexture)(context, 1, GL_TEXTURE_2D, 1, name, &error);
	CHECK(shared && !error);
	if (!render) {
		UINT target = 0, level = 0;
		CHECK(!call(ask, clGetGLTextureInfo)(shared, 0x2004, sizeof target, &target, NULL) && target == GL_TEXTURE_2D);
		CHECK(!call(ask, clGetGLTextureInfo)(shared, 0x2005, sizeof level, &level, NULL) && level == 1);
	}
	CHECK(!acquire(queue, 1, &shared, 0, NULL, NULL));
	CHECK(!call(move_image, clEnqueueReadImage)(queue, shared, 1, origin, region, 0, 0, seen, 0, NULL, NULL));
	for (y = 0; y < HEIGHT; ++y)
		for (x = 0; x < WIDTH; ++x) {
			CHECK(seen[y][x] == pixels[y][x]);
			pixels[y][x] = 0xff000000 | y * 7 | x << 16;
		}
	CHECK(!call(move_image, clEnqueueWriteImage)(queue, shared, 1, origin, region, 0, 0, pixels, 0, NULL, NULL));
	CHECK(!release(queue, 1, &shared, 0, NULL, NULL));
	CHECK(!wglGetCurrentContext() == !current);
	CHECK(wglMakeCurrent(dc, drawing));
	glReadPixels(0, 0, WIDTH, HEIGHT, GL_RGBA, GL_UNSIGNED_BYTE, seen);
	for (y = 0; y < HEIGHT; ++y)
		for (x = 0; x < WIDTH; ++x)
			CHECK(seen[y][x] == pixels[y][x]);
	CHECK(!call(on_one, clReleaseMemObject)(shared));
	bind_frame(GL_FRAMEBUFFER, 0);
	CHECK(glGetError() == GL_NO_ERROR);
	return 0;
}

int raven_entry(void)
{
	PIXELFORMATDESCRIPTOR format = {sizeof format, 1, PFD_DRAW_TO_WINDOW | PFD_SUPPORT_OPENGL | PFD_DOUBLEBUFFER, PFD_TYPE_RGBA, 32};
	const HWND window = CreateWindowExW(0, L"STATIC", L"", WS_POPUP, 0, 0, 64, 64, NULL, NULL, NULL, NULL);
	int failed;
	dc = GetDC(window);
	CHECK(SetPixelFormat(dc, ChoosePixelFormat(dc, &format), &format));
	CHECK((drawing = wglCreateContext(dc)) && wglMakeCurrent(dc, drawing));
	if ((failed = open_all()) || (failed = check_buffer()) || (failed = check_picture(FALSE, TRUE)) || (failed = check_picture(TRUE, TRUE)))
		return failed;
	if ((failed = check_picture(FALSE, FALSE)) || (failed = check_picture(TRUE, FALSE)))
		return failed;
	CHECK(!call(on_one, clReleaseCommandQueue)(queue) && !call(on_one, clReleaseContext)(context));
	return 0;
}
