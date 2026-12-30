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

static BOOL suits(cl_object number, ID3D11Device *device)
{
	IDXGIAdapter *const adapter = adapter_of((IUnknown *)device);
	cl_object list[64];
	SIZE_T size = 0;
	BOOL all = FALSE;
	if (adapter && !open_cl()->context_info(number, CONTEXT_DEVICES, sizeof list, list, &size) && size)
		all = matching_devices(adapter, list, (UINT)(size / sizeof *list)) == size / sizeof *list;
	if (adapter)
		IDXGIAdapter_Release(adapter);
	return all;
}

/* A context the host made for a program that named a device of Direct3D with it. */
int WINAPI RavenShareContext(cl_object number, UINT version, IUnknown *given)
{
	context *const self = ALLOC(sizeof *self);
	IUnknown *ten = NULL;
	if (!self)
		return OUT_OF_HOST_MEMORY;
	/* DXVK's devices answer for both versions. */
	if ((version == 10 && FAILED(IUnknown_QueryInterface(given, &IID_ID3D10Device, (void **)&ten))) ||
		FAILED(IUnknown_QueryInterface(given, &IID_ID3D11Device, (void **)&self->device)) || !suits(number, self->device)) {
		if (self->device)
			ID3D11Device_Release(self->device);
		if (ten)
			IUnknown_Release(ten);
		FREE(self);
		return ERROR_OF(version, INVALID_DEVICE);
	}
	if (ten)
		IUnknown_Release(ten);
	self->number = number;
	self->version = version;
	ID3D11Device_GetImmediateContext(self->device, &self->immediate);
	/* The program may draw on one thread while it acquires on another. */
	if (SUCCEEDED(ID3D11DeviceContext_QueryInterface(self->immediate, &IID_ID3D11Multithread, (void **)&self->guard)))
		ID3D11Multithread_SetMultithreadProtected(self->guard, TRUE);
	EnterCriticalSection(&lock);
	self->next = contexts;
	contexts = self;
	LeaveCriticalSection(&lock);
	return 0;
}

static void drop_memory(memory *self)
{
	if (self->copy)
		ID3D11Resource_Release(self->copy);
	if (self->resource)
		ID3D11Resource_Release(self->resource);
	if (self->guard)
		ID3D11Multithread_Release(self->guard);
	if (self->immediate)
		ID3D11DeviceContext_Release(self->immediate);
	FREE(self);
}

/* The program's last reference to a context or an object is gone. */
void WINAPI RavenShareForget(cl_object number)
{
	context **above, *owner;
	memory **before, *self;
	EnterCriticalSection(&lock);
	for (above = &contexts; *above && (*above)->number != number; above = &(*above)->next)
		;
	if ((owner = *above))
		*above = owner->next;
	for (before = &memories; *before && (*before)->number != number; before = &(*before)->next)
		;
	if ((self = *before))
		*before = self->next;
	LeaveCriticalSection(&lock);
	if (owner) {
		if (owner->guard)
			ID3D11Multithread_Release(owner->guard);
		ID3D11DeviceContext_Release(owner->immediate);
		ID3D11Device_Release(owner->device);
		FREE(owner);
	}
	if (self)
		drop_memory(self);
}

static int list_devices(UINT version, cl_object platform, UINT source, IUnknown *object, UINT set, UINT room, cl_object *list, UINT *count)
{
	const UINT first = version == 10 ? 0x4010 : 0x4019;
	IDXGIAdapter *adapter = NULL;
	cl_object found[64];
	UINT all = 0, index;
	int status;
	if (source < first || source > first + 1 || set < first + 2 || set > first + 3 || (!room && list) || (!list && !count) || !object)
		return INVALID_VALUE;
	if ((status = open_cl()->devices(platform, 0xffffffff, ARRAYSIZE(found), found, &all)))
		return status;
	if (source == first)
		adapter = adapter_of(object);
	else if (FAILED(IUnknown_QueryInterface(object, &IID_IDXGIAdapter, (void **)&adapter)))
		adapter = NULL;
	all = adapter ? matching_devices(adapter, found, min(all, ARRAYSIZE(found))) : 0;
	if (adapter)
		IDXGIAdapter_Release(adapter);
	for (index = 0; list && index < min(all, room); ++index)
		list[index] = found[index];
	if (count)
		*count = all;
	return all ? 0 : DEVICE_NOT_FOUND;
}

/* ---- objects ---- */

typedef struct {
	UINT order, type;
} image_format;

typedef struct {
	UINT type;
	SIZE_T width, height, depth, array, row, slice;
	UINT levels, samples;
	cl_object from;
} image_description;

enum { R = 0x10b0, RG = 0x10b2, RGBA = 0x10b5, BGRA = 0x10b6 };
enum { SNORM8 = 0x10d0, SNORM16, UNORM8, UNORM16, SIGNED8 = 0x10d7, SIGNED16, SIGNED32, UNSIGNED8, UNSIGNED16, UNSIGNED32, HALF, FLOAT32 };

/* The formats the specification has an image for. */
static const struct {
	DXGI_FORMAT direct;
	image_format compute;
} formats[] = {
	{DXGI_FORMAT_R32G32B32A32_FLOAT, {RGBA, FLOAT32}}, {DXGI_FORMAT_R32G32B32A32_UINT, {RGBA, UNSIGNED32}}, {DXGI_FORMAT_R32G32B32A32_SINT, {RGBA, SIGNED32}},
	{DXGI_FORMAT_R16G16B16A16_FLOAT, {RGBA, HALF}}, {DXGI_FORMAT_R16G16B16A16_UNORM, {RGBA, UNORM16}}, {DXGI_FORMAT_R16G16B16A16_UINT, {RGBA, UNSIGNED16}},
	{DXGI_FORMAT_R16G16B16A16_SNORM, {RGBA, SNORM16}}, {DXGI_FORMAT_R16G16B16A16_SINT, {RGBA, SIGNED16}}, {DXGI_FORMAT_B8G8R8A8_UNORM, {BGRA, UNORM8}},
	{DXGI_FORMAT_R8G8B8A8_UNORM, {RGBA, UNORM8}}, {DXGI_FORMAT_R8G8B8A8_UINT, {RGBA, UNSIGNED8}}, {DXGI_FORMAT_R8G8B8A8_SNORM, {RGBA, SNORM8}},
	{DXGI_FORMAT_R8G8B8A8_SINT, {RGBA, SIGNED8}}, {DXGI_FORMAT_R32G32_FLOAT, {RG, FLOAT32}}, {DXGI_FORMAT_R32G32_UINT, {RG, UNSIGNED32}},
	{DXGI_FORMAT_R32G32_SINT, {RG, SIGNED32}}, {DXGI_FORMAT_R16G16_FLOAT, {RG, HALF}}, {DXGI_FORMAT_R16G16_UNORM, {RG, UNORM16}},
	{DXGI_FORMAT_R16G16_UINT, {RG, UNSIGNED16}}, {DXGI_FORMAT_R16G16_SNORM, {RG, SNORM16}}, {DXGI_FORMAT_R16G16_SINT, {RG, SIGNED16}},
	{DXGI_FORMAT_R8G8_UNORM, {RG, UNORM8}}, {DXGI_FORMAT_R8G8_UINT, {RG, UNSIGNED8}}, {DXGI_FORMAT_R8G8_SNORM, {RG, SNORM8}},
	{DXGI_FORMAT_R8G8_SINT, {RG, SIGNED8}}, {DXGI_FORMAT_R32_FLOAT, {R, FLOAT32}}, {DXGI_FORMAT_R32_UINT, {R, UNSIGNED32}},
	{DXGI_FORMAT_R32_SINT, {R, SIGNED32}}, {DXGI_FORMAT_R16_FLOAT, {R, HALF}}, {DXGI_FORMAT_R16_UNORM, {R, UNORM16}},
	{DXGI_FORMAT_R16_UINT, {R, UNSIGNED16}}, {DXGI_FORMAT_R16_SNORM, {R, SNORM16}}, {DXGI_FORMAT_R16_SINT, {R, SIGNED16}},
	{DXGI_FORMAT_R8_UNORM, {R, UNORM8}}, {DXGI_FORMAT_R8_UINT, {R, UNSIGNED8}}, {DXGI_FORMAT_R8_SNORM, {R, SNORM8}}, {DXGI_FORMAT_R8_SINT, {R, SIGNED8}},
};

static const image_format *find_format(DXGI_FORMAT wanted)
{
	UINT index;
	for (index = 0; index < ARRAYSIZE(formats); ++index)
		if (formats[index].direct == wanted)
			return &formats[index].compute;
	return NULL;
}

/* What a resource is, and a copy of the part of it that is shared, which the processor can reach. */
static int measure(const context *owner, memory *self, D3D11_RESOURCE_DIMENSION kind, const image_format **format)
{
	const UINT reach = D3D11_CPU_ACCESS_READ | D3D11_CPU_ACCESS_WRITE;
	const int unfit = ERROR_OF(owner->version, INVALID_RESOURCE);
	D3D11_USAGE usage;
	HRESULT made;
	UINT level;
	self->picture = kind != D3D11_RESOURCE_DIMENSION_BUFFER;
	if (kind == D3D11_RESOURCE_DIMENSION_BUFFER) {
		D3D11_BUFFER_DESC about;
		ID3D11Buffer_GetDesc((ID3D11Buffer *)self->resource, &about);
		const D3D11_BUFFER_DESC copy = {about.ByteWidth, D3D11_USAGE_STAGING, 0, reach};
		self->region[0] = about.ByteWidth;
		if ((usage = about.Usage) == D3D11_USAGE_IMMUTABLE)
			return unfit;
		made = ID3D11Device_CreateBuffer(owner->device, &copy, NULL, (ID3D11Buffer **)&self->copy);
	} else if (kind == D3D11_RESOURCE_DIMENSION_TEXTURE2D) {
		D3D11_TEXTURE2D_DESC about;
		ID3D11Texture2D_GetDesc((ID3D11Texture2D *)self->resource, &about);
		if ((usage = about.Usage) == D3D11_USAGE_IMMUTABLE || about.SampleDesc.Count != 1)
			return unfit;
		if (self->part >= about.MipLevels * about.ArraySize)
			return INVALID_VALUE;
		if (!(*format = find_format(about.Format)))
			return INVALID_FORMAT_DESCRIPTOR;
		level = self->part % about.MipLevels;
		const D3D11_TEXTURE2D_DESC copy = {max(about.Width >> level, 1), max(about.Height >> level, 1), 1, 1, about.Format, {1, 0}, D3D11_USAGE_STAGING, 0, reach};
		self->region[0] = copy.Width;
		self->region[1] = copy.Height;
		self->region[2] = 1;
		made = ID3D11Device_CreateTexture2D(owner->device, &copy, NULL, (ID3D11Texture2D **)&self->copy);
	} else {
		D3D11_TEXTURE3D_DESC about;
		ID3D11Texture3D_GetDesc((ID3D11Texture3D *)self->resource, &about);
		if ((usage = about.Usage) == D3D11_USAGE_IMMUTABLE)
			return unfit;
		if (self->part >= about.MipLevels)
			return INVALID_VALUE;
		if (!(*format = find_format(about.Format)))
			return INVALID_FORMAT_DESCRIPTOR;
		level = self->part;
		const D3D11_TEXTURE3D_DESC copy = {max(about.Width >> level, 1), max(about.Height >> level, 1), max(about.Depth >> level, 1), 1, about.Format,
			D3D11_USAGE_STAGING, 0, reach};
		self->region[0] = copy.Width;
		self->region[1] = copy.Height;
		self->region[2] = copy.Depth;
		made = ID3D11Device_CreateTexture3D(owner->device, &copy, NULL, (ID3D11Texture3D **)&self->copy);
	}
	self->dynamic = usage == D3D11_USAGE_DYNAMIC;
	return SUCCEEDED(made) ? 0 : OUT_OF_RESOURCES;
}

/* Finds the resource behind the program's pointer, of the kind the function is for and of the context's own device. */
static int open_resource(const context *owner, memory *self, IUnknown *given, D3D11_RESOURCE_DIMENSION kind)
{
	const int unfit = ERROR_OF(owner->version, INVALID_RESOURCE);
	D3D11_RESOURCE_DIMENSION found;
	ID3D11Device *device;
	const memory *other;
	if (!given || FAILED(IUnknown_QueryInterface(given, &IID_ID3D11Resource, (void **)&self->resource)))
		return unfit;
	ID3D11Resource_GetType(self->resource, &found);
	ID3D11Resource_GetDevice(self->resource, &device);
	ID3D11Device_Release(device);
	if (found != kind || device != owner->device)
		return unfit;
	for (other = memories; other; other = other->next)
		if (other->resource == self->resource && other->part == self->part)
			return unfit;
	return 0;
}

static cl_object make(UINT version, cl_object number, ULONGLONG flags, IUnknown *given, UINT part, D3D11_RESOURCE_DIMENSION kind, int *error)
{
	memory *const self = ALLOC(sizeof *self);
	const image_format *format = NULL;
	const context *owner;
	int status = self ? 0 : OUT_OF_HOST_MEMORY;
	EnterCriticalSection(&lock);
	owner = find_context(number);
	if (!status && (!owner || owner->version != version))
		status = INVALID_CONTEXT;
	else if (!status && flags != MEM_READ_ONLY && flags != MEM_WRITE_ONLY && flags != MEM_READ_WRITE)
		status = INVALID_VALUE;
	if (!status) {
		self->part = part;
		self->version = version;
		self->context = number;
		self->unwritten = flags == MEM_READ_ONLY;
		ID3D11DeviceContext_AddRef(self->immediate = owner->immediate);
		if (owner->guard)
			ID3D11Multithread_AddRef(self->guard = owner->guard);
		if (!(status = open_resource(owner, self, given, kind)))
			status = measure(owner, self, kind, &format);
	}
	if (!status && self->picture) {
		const BOOL deep = kind == D3D11_RESOURCE_DIMENSION_TEXTURE3D;
		const image_description about = {deep ? IMAGE_3D : IMAGE_2D, self->region[0], self->region[1], deep ? self->region[2] : 0};
		self->number = open_cl()->make_image(number, flags, format, &about, NULL, &status);
		if (status == FORMAT_NOT_SUPPORTED)
			status = INVALID_FORMAT_DESCRIPTOR;
	} else if (!status)
		self->number = open_cl()->make_buffer(number, flags, self->region[0], NULL, &status);
	if (!status) {
		RavenComputeShare(self->number, given, part, version);
		self->next = memories;
		memories = self;
	}
	LeaveCriticalSection(&lock);
	if (error)
		*error = status;
	if (status && self)
		drop_memory(self);
	return status ? NULL : self->number;
}

/* ---- acquiring and releasing ---- */

static memory *find_memory(cl_object number, UINT version)
{
	memory *item;
	for (item = memories; item && (item->number != number || item->version != version); item = item->next)
		;
	return item;
}

/* The bytes go one way between the copy and OpenCL's own object; written ones are taken from the copy before the call returns. */
static int move(cl_object queue, const memory *self, int way, D3D11_MAPPED_SUBRESOURCE *mapped)
{
	static const SIZE_T origin[3];
	const BOOL solid = self->region[2] > 1;
	return self->picture ? open_cl()->move_image[way](queue, self->number, way == READ, origin, self->region, mapped->RowPitch,
		solid ? mapped->DepthPitch : 0, mapped->pData, 0, NULL, NULL) :
		open_cl()->move_buffer[way](queue, self->number, way == READ, 0, self->region[0], mapped->pData, 0, NULL, NULL);
}

static int take_from_direct(cl_object queue, memory *self)
{
	ID3D11DeviceContext *const immediate = self->immediate;
	D3D11_MAPPED_SUBRESOURCE mapped;
	int status = OUT_OF_RESOURCES;
	ID3D11DeviceContext_CopySubresourceRegion(immediate, self->copy, 0, 0, 0, 0, self->resource, self->part, NULL);
	if (SUCCEEDED(ID3D11DeviceContext_Map(immediate, self->copy, 0, D3D11_MAP_READ, 0, &mapped))) {
		status = move(queue, self, WRITE, &mapped);
		ID3D11DeviceContext_Unmap(immediate, self->copy, 0);
	}
	return status;
}

/* Direct3D takes nothing but what the processor writes into a dynamic resource. */
static int give_to_direct(cl_object queue, memory *self)
{
	ID3D11DeviceContext *const immediate = self->immediate;
	ID3D11Resource *const target = self->dynamic ? self->resource : self->copy;
	const UINT part = self->dynamic ? self->part : 0;
	D3D11_MAPPED_SUBRESOURCE mapped;
	int status;
	if (self->unwritten)
		return 0;
	if (FAILED(ID3D11DeviceContext_Map(immediate, target, part, self->dynamic ? D3D11_MAP_WRITE_DISCARD : D3D11_MAP_WRITE, 0, &mapped)))
		return OUT_OF_RESOURCES;
	status = move(queue, self, READ, &mapped);
	ID3D11DeviceContext_Unmap(immediate, target, part);
	if (!status && !self->dynamic)
		ID3D11DeviceContext_CopySubresourceRegion(immediate, self->resource, self->part, 0, 0, 0, self->copy, 0, NULL);
	return status;
}

static int check_objects(UINT version, cl_object queue, UINT count, const cl_object *list, BOOL acquire)
{
	cl_object owner = NULL;
	const context *found;
	UINT index;
	if (open_cl()->queue_info(queue, QUEUE_CONTEXT, sizeof owner, &owner, NULL))
		return INVALID_QUEUE;
	if (!(found = find_context(owner)) || found->version != version)
		return INVALID_CONTEXT;
	for (index = 0; index < count; ++index) {
		const memory *const self = find_memory(list[index], version);
		if (!self || self->context != owner)
			return INVALID_MEMORY;
		if (self->acquired == acquire)
			return ERROR_OF(version, acquire ? ALREADY_ACQUIRED : NOT_ACQUIRED);
	}
	return 0;
}

static int pass(UINT version, cl_object queue, UINT count, const cl_object *list, UINT waits, const cl_object *wait, cl_object *event, BOOL acquire)
{
	const compute *const cl = open_cl();
	ID3D11Multithread *guard = NULL;
	UINT index;
	int status;
	if (!count != !list)
		return INVALID_VALUE;
	if (!waits != !wait)
		return INVALID_WAIT_LIST;
	if (!count)
		return 0;
	EnterCriticalSection(&lock);
	/* The commands before a release come to their end first, and those after an acquire wait for it, on any queue. */
	if (!(status = check_objects(version, queue, count, list, acquire)) && !(status = cl->barrier(queue, waits, wait, NULL))) {
		if ((guard = find_memory(list[0], version)->guard))
			ID3D11Multithread_Enter(guard);
		for (index = 0; !status && index < count; ++index) {
			memory *const self = find_memory(list[index], version);
			if (!(status = acquire ? take_from_direct(queue, self) : give_to_direct(queue, self)))
				self->acquired = acquire;
		}
		if (!acquire)
			ID3D11DeviceContext_Flush(find_memory(list[0], version)->immediate);
		if (guard)
			ID3D11Multithread_Leave(guard);
	}
	if (!status && !(status = cl->barrier(queue, 0, NULL, event)) && event)
		RavenComputeLabel(*event, (acquire ? COMMAND_ACQUIRE : COMMAND_RELEASE) + (version == 11 ? 9 : 0));
	LeaveCriticalSection(&lock);
	return status;
}

/* ---- the functions of each version ---- */

#define VERSION(number) \
	int WINAPI clGetDeviceIDsFromD3D##number##KHR(cl_object platform, UINT source, void *object, UINT set, UINT room, cl_object *list, UINT *count) \
	{ return list_devices(number, platform, source, object, set, room, list, count); } \
	cl_object WINAPI clCreateFromD3D##number##BufferKHR(cl_object owner, ULONGLONG flags, IUnknown *given, int *error) \
	{ return make(number, owner, flags, given, 0, D3D11_RESOURCE_DIMENSION_BUFFER, error); } \
	cl_object WINAPI clCreateFromD3D##number##Texture2DKHR(cl_object owner, ULONGLONG flags, IUnknown *given, UINT part, int *error) \
	{ return make(number, owner, flags, given, part, D3D11_RESOURCE_DIMENSION_TEXTURE2D, error); } \
	cl_object WINAPI clCreateFromD3D##number##Texture3DKHR(cl_object owner, ULONGLONG flags, IUnknown *given, UINT part, int *error) \
	{ return make(number, owner, flags, given, part, D3D11_RESOURCE_DIMENSION_TEXTURE3D, error); } \
	int WINAPI clEnqueueAcquireD3D##number##ObjectsKHR(cl_object queue, UINT count, const cl_object *list, UINT waits, const cl_object *wait, cl_object *event) \
	{ return pass(number, queue, count, list, waits, wait, event, TRUE); } \
	int WINAPI clEnqueueReleaseD3D##number##ObjectsKHR(cl_object queue, UINT count, const cl_object *list, UINT waits, const cl_object *wait, cl_object *event) \
	{ return pass(number, queue, count, list, waits, wait, event, FALSE); }

VERSION(10)
VERSION(11)
