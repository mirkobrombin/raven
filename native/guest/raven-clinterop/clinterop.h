/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
#pragma once
#define COBJMACROS
#define CINTERFACE
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <d3d10.h>
#include <d3d11.h>
#include <d3d11_4.h>

#define ALLOC(size) HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, (size))
#define FREE(block) HeapFree(GetProcessHeap(), 0, (block))

/* The parts of OpenCL these files speak of. */
typedef void *cl_object;
enum {
	DEVICE_NOT_FOUND = -1, FORMAT_NOT_SUPPORTED = -10, OUT_OF_RESOURCES = -5, OUT_OF_HOST_MEMORY = -6, INVALID_VALUE = -30, INVALID_CONTEXT = -34,
	INVALID_QUEUE = -36, INVALID_MEMORY = -38, INVALID_FORMAT_DESCRIPTOR = -39, INVALID_WAIT_LIST = -57, INVALID_OPERATION = -59, INVALID_GL_OBJECT = -60,
	INVALID_MIP_LEVEL = -62, INVALID_SHARE_GROUP = -1000
};
enum { ORDER_R = 0x10b0, ORDER_RG = 0x10b2, ORDER_RGBA = 0x10b5, ORDER_BGRA = 0x10b6, ORDER_SRGBA = 0x10c1 };
enum { SNORM8 = 0x10d0, SNORM16, UNORM8, UNORM16, SIGNED8 = 0x10d7, SIGNED16, SIGNED32, UNSIGNED8, UNSIGNED16, UNSIGNED32, HALF, FLOAT32 };

typedef struct {
	UINT order, type;
} image_format;
enum { DEVICE_TYPE = 0x1000, DEVICE_VENDOR = 0x1001, DEVICE_UUID = 0x106a, DEVICE_PCI = 0x410f, CONTEXT_DEVICES = 0x1081, QUEUE_CONTEXT = 0x1090 };
enum { TYPE_CPU = 2 };

typedef struct {
	int (WINAPI *platforms)(UINT room, cl_object *list, UINT *count);
	int (WINAPI *devices)(cl_object platform, ULONGLONG type, UINT room, cl_object *list, UINT *count);
	int (WINAPI *device_info)(cl_object device, UINT what, SIZE_T room, void *value, SIZE_T *needed);
	int (WINAPI *context_info)(cl_object context, UINT what, SIZE_T room, void *value, SIZE_T *needed);
	int (WINAPI *queue_info)(cl_object queue, UINT what, SIZE_T room, void *value, SIZE_T *needed);
	cl_object (WINAPI *make_buffer)(cl_object context, ULONGLONG flags, SIZE_T size, void *from, int *error);
	cl_object (WINAPI *make_image)(cl_object context, ULONGLONG flags, const void *format, const void *about, void *from, int *error);
	int (WINAPI *move_buffer[2])(cl_object queue, cl_object memory, UINT blocking, SIZE_T offset, SIZE_T size, void *bits, UINT count,
		const cl_object *list, cl_object *event);
	int (WINAPI *move_image[2])(cl_object queue, cl_object memory, UINT blocking, const SIZE_T *origin, const SIZE_T *region, SIZE_T row, SIZE_T slice,
		void *bits, UINT count, const cl_object *list, cl_object *event);
	int (WINAPI *barrier)(cl_object queue, UINT count, const cl_object *list, cl_object *event);
} compute;

const compute *open_cl(void);

/* The devices of a platform or context that are the adapter a program draws on. */
IDXGIAdapter *adapter_of(IUnknown *device);
UINT matching_devices(IDXGIAdapter *adapter, cl_object *list, UINT count);

UINT devices_drawing(cl_object *list, UINT count);
BOOL holds_text(const char *text, const char *part);

/* The program's context of OpenGL, and one of the component's that shares its objects. */
typedef struct {
	HDC dc, before_dc;
	HGLRC given, own, before;
} drawing_home;

typedef struct drawing drawing;
BOOL enter_drawing(drawing_home *home);
void leave_drawing(drawing_home *home);
void close_drawing_home(drawing_home *home);
UINT drawing_vendor(BOOL *software);
/* An object, also given where its opening fails, and closed by the caller either way. No target is a buffer. */
int open_drawing(UINT target, int level, UINT name, drawing **out, image_format *format, SIZE_T region[3]);
void close_drawing(drawing *self);
void *fetch_drawing(drawing *self);
void *drawing_bits(const drawing *self);
BOOL store_drawing(drawing *self);
void describe_drawing(const drawing *self, UINT *kind, UINT *name, UINT *target, UINT *level);
UINT drawing_pixel(const drawing *self);

/* The host's side: what an object says of itself when the program asks. */
void WINAPI RavenComputeShare(cl_object memory, void *resource, UINT part, UINT version);
void WINAPI RavenComputeLabel(cl_object event, UINT command);
