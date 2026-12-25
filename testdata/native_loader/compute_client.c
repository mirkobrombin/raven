/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* OpenCL through the system's opencl.dll: what the platform and its device say, buffers read, written, mapped and kept in the program's
 * own memory, images, a kernel run over them, binaries, events and the functions a program gives them. */
#include <windows.h>

#define CHECK(condition) do { ++checks; if (!(condition)) return __LINE__; } while (0)

typedef struct object *object;
typedef ULONGLONG wide;
typedef void (WINAPI *event_heard)(object event, int status, void *user);
typedef void (WINAPI *program_heard)(object program, void *user);

typedef int (WINAPI *list_platforms)(UINT, object *, UINT *);
typedef int (WINAPI *list_devices)(object, wide, UINT, object *, UINT *);
typedef int (WINAPI *ask)(object, UINT, SIZE_T, void *, SIZE_T *);
typedef int (WINAPI *ask_about)(object, object, UINT, SIZE_T, void *, SIZE_T *);
typedef object (WINAPI *make_context)(const INT_PTR *, UINT, const object *, void *, void *, int *);
typedef object (WINAPI *make_queue)(object, object, wide, int *);
typedef object (WINAPI *make_buffer)(object, wide, SIZE_T, void *, int *);
typedef object (WINAPI *make_part)(object, wide, UINT, const void *, int *);
typedef object (WINAPI *make_image)(object, wide, const void *, const void *, void *, int *);
typedef int (WINAPI *move)(object, object, BOOL, SIZE_T, SIZE_T, void *, UINT, const object *, object *);
typedef int (WINAPI *move_box)(object, object, BOOL, const SIZE_T *, const SIZE_T *, const SIZE_T *, SIZE_T, SIZE_T, SIZE_T, SIZE_T, void *, UINT, const object *, object *);
typedef int (WINAPI *move_image)(object, object, BOOL, const SIZE_T *, const SIZE_T *, SIZE_T, SIZE_T, void *, UINT, const object *, object *);
typedef void *(WINAPI *map)(object, object, BOOL, wide, SIZE_T, SIZE_T, UINT, const object *, object *, int *);
typedef int (WINAPI *unmap)(object, object, void *, UINT, const object *, object *);
typedef object (WINAPI *make_program)(object, UINT, const char **, const SIZE_T *, int *);
typedef object (WINAPI *load_program)(object, UINT, const object *, const SIZE_T *, const BYTE **, int *, int *);
typedef int (WINAPI *build)(object, UINT, const object *, const char *, program_heard, void *);
typedef object (WINAPI *make_kernel)(object, const char *, int *);
typedef int (WINAPI *set_argument)(object, UINT, SIZE_T, const void *);
typedef int (WINAPI *run)(object, object, UINT, const SIZE_T *, const SIZE_T *, const SIZE_T *, UINT, const object *, object *);
typedef int (WINAPI *on_one)(object);
typedef object (WINAPI *make_event)(object, int *);
typedef int (WINAPI *set_status)(object, int);
typedef int (WINAPI *hear)(object, int, event_heard, void *);
typedef int (WINAPI *wait_all)(UINT, const object *);
typedef void *(WINAPI *by_name)(object, const char *);

static HMODULE library;
static object platform, device, context, queue, program;
static int checks;
#define call(type, name) ((type)(void *)GetProcAddress(library, #name))

static const char source[] =
	"kernel void scale(global int *data, int factor, local int *room) {\n"
	"	room[0] = factor;\n"
	"	data[get_global_id(0)] = data[get_global_id(0)] * room[0] + (int)get_global_id(0);\n"
	"}\n"
	"kernel void shade(read_only image2d_t from, global uint *to) {\n"
	"	const sampler_t nearest = CLK_NORMALIZED_COORDS_FALSE | CLK_ADDRESS_CLAMP_TO_EDGE | CLK_FILTER_NEAREST;\n"
	"	const int x = get_global_id(0), y = get_global_id(1);\n"
	"	to[y * get_image_width(from) + x] = read_imageui(from, nearest, (int2)(x, y)).x + 1;\n"
	"}\n";

static int check_platform(void)
{
	object found[4];
	char text[4096];
	UINT count = 0, version = 0;
	SIZE_T size = 0, sizes[3];
	wide memory = 0;
	CHECK(!call(list_platforms, clGetPlatformIDs)(4, found, &count) && count);
	platform = found[0];
	CHECK(!call(ask, clGetPlatformInfo)(platform, 0x902, sizeof text, text, &size) && size > 1 && !text[size - 1]);
	CHECK(call(ask, clGetPlatformInfo)(platform, 0x902, 1, text, NULL) == -30);
	CHECK(!call(list_devices, clGetDeviceIDs)(platform, 0xffffffff, 1, &device, &count) && device);
	CHECK(call(list_devices, clGetDeviceIDs)(device, 0xffffffff, 1, found, &count) == -32);
	CHECK(!call(ask, clGetDeviceInfo)(device, 0x1005, sizeof sizes, sizes, &size) && size == sizeof sizes && sizes[0]);
	CHECK(!call(ask, clGetDeviceInfo)(device, 0x101f, sizeof memory, &memory, NULL) && memory > 1 << 20);
	CHECK(!call(ask, clGetDeviceInfo)(device, 0x1031, sizeof found[0], found, &size) && size == sizeof found[0] && found[0] == platform);
	CHECK(!call(ask, clGetDeviceInfo)(device, 0x1002, sizeof version, &version, NULL) && version);
	const INT_PTR properties[] = {0x1084, (INT_PTR)platform, 0};
	INT_PTR told[4];
	int error = 1;
	context = call(make_context, clCreateContext)(properties, 1, &device, NULL, NULL, &error);
	CHECK(context && !error);
	CHECK(!call(ask, clGetContextInfo)(context, 0x1082, sizeof told, told, &size) && size == sizeof properties && told[1] == (INT_PTR)platform && !told[2]);
	CHECK(!call(ask, clGetContextInfo)(context, 0x1081, sizeof found, found, &size) && size == sizeof found[0] && found[0] == device);
	queue = call(make_queue, clCreateCommandQueue)(context, device, 0, &error);
	CHECK(queue && !error);
	CHECK(!call(make_queue, clCreateCommandQueue)(device, device, 0, &error) && error == -34);
	void *const named = call(by_name, clGetExtensionFunctionAddressForPlatform)(platform, "clFinish");
	CHECK(named == (void *)GetProcAddress(library, "clFinish"));
	return 0;
}
