/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* cl_khr_d3d10_sharing and cl_khr_d3d11_sharing: buffers and textures of Direct3D that OpenCL reads and writes. A program acquires an object
 * before OpenCL uses it and releases it before Direct3D does, and these are the moments its bytes pass from one to the other: OpenCL works
 * on a buffer or image of its own with the same size and format. The host hands these functions out by name, and calls RavenShareContext
 * and RavenShareForget itself as contexts and objects come and go. */
#define INITGUID
#include "clinterop.h"

enum { WRITE, READ };
/* The errors of the two versions follow each other in the same order. */
enum { INVALID_DEVICE, INVALID_RESOURCE, ALREADY_ACQUIRED, NOT_ACQUIRED };
#define ERROR_OF(version, which) ((version) == 10 ? -1002 - (which) : -1006 - (which))
enum { MEM_READ_WRITE = 1, MEM_WRITE_ONLY = 2, MEM_READ_ONLY = 4, IMAGE_2D = 0x10f1, IMAGE_3D = 0x10f2 };
/* What an event says its command was, for version 10; those of 11 come nine later. */
enum { COMMAND_ACQUIRE = 0x4017, COMMAND_RELEASE = 0x4018 };

typedef struct context {
	struct context *next;
	cl_object number;
	UINT version;
	ID3D11Device *device;
	ID3D11DeviceContext *immediate;
	ID3D11Multithread *guard;
} context;

typedef struct memory {
	struct memory *next;
	cl_object number, context;
	UINT version, part;
	ID3D11Resource *resource, *copy;
	ID3D11DeviceContext *immediate;
	ID3D11Multithread *guard;
	/* Bytes of a buffer, or pixels of a picture. */
	SIZE_T region[3];
	BOOL picture, dynamic, unwritten, acquired;
} memory;

static CRITICAL_SECTION lock;
static context *contexts;
static memory *memories;
static compute calls;

BOOL WINAPI DllMain(HINSTANCE self, DWORD reason, void *reserved)
{
	(void)reserved;
	if (reason == DLL_PROCESS_ATTACH) {
		DisableThreadLibraryCalls(self);
		InitializeCriticalSection(&lock);
	}
	return TRUE;
}

/* The program asked the library for these functions, so it is there. */
const compute *open_cl(void)
{
	const HMODULE library = GetModuleHandleW(L"opencl.dll");
	if (calls.barrier)
		return &calls;
#define FIND(member, name) *(void **)&calls.member = (void *)GetProcAddress(library, name)
	FIND(devices, "clGetDeviceIDs");
	FIND(device_info, "clGetDeviceInfo");
	FIND(context_info, "clGetContextInfo");
	FIND(queue_info, "clGetCommandQueueInfo");
	FIND(make_buffer, "clCreateBuffer");
	FIND(make_image, "clCreateImage");
	FIND(move_buffer[WRITE], "clEnqueueWriteBuffer");
	FIND(move_buffer[READ], "clEnqueueReadBuffer");
	FIND(move_image[WRITE], "clEnqueueWriteImage");
	FIND(move_image[READ], "clEnqueueReadImage");
	FIND(barrier, "clEnqueueBarrierWithWaitList");
#undef FIND
	return &calls;
}

/* ---- contexts ---- */

static context *find_context(cl_object number)
{
	context *item;
	for (item = contexts; item && item->number != number; item = item->next)
		;
	return item;
}
