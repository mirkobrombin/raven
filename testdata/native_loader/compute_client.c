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

static int check_buffers(void)
{
	int data[64], back[64], kept[64], error = 1;
	object event = NULL, found = NULL;
	for (int index = 0; index < 64; ++index)
		data[index] = index * 3;
	const object buffer = call(make_buffer, clCreateBuffer)(context, 1 | 32, sizeof data, data, &error);
	CHECK(buffer && !error);
	CHECK(!call(move, clEnqueueReadBuffer)(queue, buffer, TRUE, 16, 32, back, 0, NULL, NULL) && back[0] == 12 && back[7] == 33);
	back[0] = 1000;
	CHECK(!call(move, clEnqueueWriteBuffer)(queue, buffer, FALSE, 0, 4, back, 0, NULL, NULL));
	back[0] = 0;
	/* A reading that does not block has its data once its event is complete. */
	CHECK(!call(move, clEnqueueReadBuffer)(queue, buffer, FALSE, 0, sizeof back, back, 0, NULL, &event) && event);
	CHECK(!call(wait_all, clWaitForEvents)(1, &event) && back[0] == 1000 && back[63] == 189);
	CHECK(!call(on_one, clReleaseEvent)(event));
	CHECK(call(on_one, clReleaseEvent)(event) == -58);
	/* The middle of a square of eight by eight. */
	const SIZE_T from[3] = {8, 2, 0}, to[3] = {4, 1, 0}, region[3] = {16, 4, 1};
	ZeroMemory(back, sizeof back);
	CHECK(!call(move_box, clEnqueueReadBufferRect)(queue, buffer, TRUE, from, to, region, 32, 0, 32, 0, back, 0, NULL, NULL));
	CHECK(back[9] == 54 && back[12] == 63 && !back[13] && !back[8] && back[33] == 126 && !back[41]);
	int *const mapped = call(map, clEnqueueMapBuffer)(queue, buffer, TRUE, 3, 128, 64, 0, NULL, NULL, &error);
	CHECK(mapped && !error && mapped[0] == 96 && mapped[15] == 141);
	mapped[1] = -7;
	CHECK(!call(unmap, clEnqueueUnmapMemObject)(queue, buffer, mapped, 0, NULL, NULL));
	CHECK(call(unmap, clEnqueueUnmapMemObject)(queue, buffer, mapped, 0, NULL, NULL) == -30);
	CHECK(!call(move, clEnqueueReadBuffer)(queue, buffer, TRUE, 132, 4, back, 0, NULL, NULL) && back[0] == -7);
	/* Memory the program keeps for the object is where its mappings are. */
	CopyMemory(kept, data, sizeof kept);
	const object own = call(make_buffer, clCreateBuffer)(context, 1 | 8, sizeof kept, kept, &error);
	const SIZE_T middle[2] = {128, 128};
	SIZE_T size = 0;
	void *pointer = NULL;
	CHECK(own && !error && !call(ask, clGetMemObjectInfo)(own, 0x1103, sizeof pointer, &pointer, &size) && pointer == kept && size == sizeof pointer);
	back[0] = 77;
	CHECK(!call(move, clEnqueueWriteBuffer)(queue, own, TRUE, 8, 4, back, 0, NULL, NULL));
	CHECK(call(map, clEnqueueMapBuffer)(queue, own, TRUE, 1, 8, 4, 0, NULL, NULL, &error) == kept + 2 && kept[2] == 77);
	CHECK(!call(unmap, clEnqueueUnmapMemObject)(queue, own, kept + 2, 0, NULL, NULL));
	CHECK(!call(make_buffer, clCreateBuffer)(context, 1 | 32, 16, NULL, &error) && error == -37);
	const object part = call(make_part, clCreateSubBuffer)(buffer, 1, 0x1220, middle, &error);
	CHECK(part && !error && !call(ask, clGetMemObjectInfo)(part, 0x1107, sizeof found, &found, NULL) && found == buffer);
	CHECK(!call(move, clEnqueueReadBuffer)(queue, part, TRUE, 0, 4, back, 0, NULL, NULL) && back[0] == 96);
	CHECK(!call(on_one, clReleaseMemObject)(part) && !call(on_one, clReleaseMemObject)(own) && !call(on_one, clReleaseMemObject)(buffer));
	CHECK(call(on_one, clRetainMemObject)(buffer) == -38);
	return 0;
}

static LONG built;
static void WINAPI hear_build(object about, void *user) { built = about == program ? *(LONG *)user : -1; }

static int check_kernel(void)
{
	const char *lines[] = {source, "kernel void none(void) {}\n"};
	const SIZE_T lengths[] = {sizeof source - 1, 0}, items = 32, group = 8;
	int data[32], back[32], error = 1, factor = 5;
	LONG expected = 9;
	object event = NULL, found = NULL;
	SIZE_T size = 0, binary_size = 0;
	char name[16];
	program = call(make_program, clCreateProgramWithSource)(context, 2, lines, lengths, &error);
	CHECK(program && !error && !call(build, clBuildProgram)(program, 1, &device, "-DUNUSED=1", hear_build, &expected));
	CHECK(built == 9);
	CHECK(!call(ask_about, clGetProgramBuildInfo)(program, device, 0x1181, sizeof error, &error, NULL) && !error);
	const object kernel = call(make_kernel, clCreateKernel)(program, "scale", &error);
	CHECK(kernel && !error);
	CHECK(!call(make_kernel, clCreateKernel)(program, "missing", &error) && error == -46);
	CHECK(!call(ask, clGetKernelInfo)(kernel, 0x1190, sizeof name, name, &size) && size == 6 && !lstrcmpA(name, "scale"));
	CHECK(!call(ask, clGetKernelInfo)(kernel, 0x1194, sizeof found, &found, NULL) && found == program);
	CHECK(!call(ask_about, clGetKernelWorkGroupInfo)(kernel, device, 0x11b0, sizeof size, &size, NULL) && size);
	for (int index = 0; index < 32; ++index)
		data[index] = index;
	const object buffer = call(make_buffer, clCreateBuffer)(context, 1 | 32, sizeof data, data, &error);
	const set_argument set = call(set_argument, clSetKernelArg);
	CHECK(!set(kernel, 0, sizeof buffer, &buffer) && !set(kernel, 1, sizeof factor, &factor) && !set(kernel, 2, 16, NULL));
	CHECK(set(kernel, 1, 2, &factor) == -51);
	CHECK(!call(run, clEnqueueNDRangeKernel)(queue, kernel, 1, NULL, &items, &group, 0, NULL, &event));
	CHECK(!call(move, clEnqueueReadBuffer)(queue, buffer, FALSE, 0, sizeof back, back, 1, &event, NULL) && !call(on_one, clFinish)(queue));
	CHECK(back[0] == 0 && back[1] == 6 && back[31] == 186);
	/* The program again from what the compiler made of it. */
	CHECK(!call(ask, clGetProgramInfo)(program, 0x1165, sizeof binary_size, &binary_size, &size) && size == sizeof size && binary_size);
	BYTE *const binary = VirtualAlloc(NULL, binary_size, MEM_COMMIT, PAGE_READWRITE);
	const BYTE *list[] = {binary};
	CHECK(!call(ask, clGetProgramInfo)(program, 0x1166, sizeof list, list, &size) && size == sizeof list);
	int loaded = 1;
	const object again = call(load_program, clCreateProgramWithBinary)(context, 1, &device, &binary_size, list, &loaded, &error);
	CHECK(again && !error && !loaded && !call(build, clBuildProgram)(again, 0, NULL, NULL, NULL, NULL));
	CHECK(!call(on_one, clReleaseProgram)(again) && !call(on_one, clReleaseEvent)(event) && !call(on_one, clReleaseMemObject)(buffer));
	CHECK(!call(on_one, clReleaseKernel)(kernel));
	return 0;
}
