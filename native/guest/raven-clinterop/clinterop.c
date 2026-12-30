/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* cl_khr_d3d10_sharing, cl_khr_d3d11_sharing and cl_khr_gl_sharing: buffers and textures of Direct3D and OpenGL that OpenCL reads and
 * writes. A program acquires an object before OpenCL uses it and releases it before the other library does, and these are the moments its
 * bytes pass from one to the other: OpenCL works on a buffer or image of its own with the same size and format. The host hands these
 * functions out by name, and calls RavenShareContext and RavenShareForget itself as contexts and objects come and go. */
#define INITGUID
#include "clinterop.h"
#include <GL/gl.h>
#include <GL/glext.h>

enum { WRITE, READ };
/* A version is that of Direct3D, or this. */
enum { VERSION_GL = 0 };
/* The errors of the two versions of Direct3D follow each other in the same order. */
enum { INVALID_DEVICE, INVALID_RESOURCE, ALREADY_ACQUIRED, NOT_ACQUIRED };
#define ERROR_OF(version, which) ((version) == 10 ? -1002 - (which) : -1006 - (which))
enum { MEM_READ_WRITE = 1, MEM_WRITE_ONLY = 2, MEM_READ_ONLY = 4, IMAGE_2D = 0x10f1, IMAGE_3D = 0x10f2, IMAGE_2D_ARRAY = 0x10f3 };
/* What an event says its command was, for version 10 and for OpenGL; those of 11 come nine later, and that of a
 * release follows each. */
enum { COMMAND_ACQUIRE = 0x4017, COMMAND_ACQUIRE_GL = 0x11ff };

typedef struct context {
	struct context *next;
	cl_object number;
	UINT version;
	ID3D11Device *device;
	ID3D11DeviceContext *immediate;
	ID3D11Multithread *guard;
	drawing_home home;
} context;

typedef struct memory {
	struct memory *next;
	cl_object number, context;
	UINT version, part;
	ID3D11Resource *resource, *copy;
	ID3D11DeviceContext *immediate;
	ID3D11Multithread *guard;
	drawing *drawn;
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
	FIND(platforms, "clGetPlatformIDs");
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

/* Whether all the devices of a context are the card of an adapter, or without one the card of the current context of OpenGL. */
static BOOL suits(cl_object number, IDXGIAdapter *adapter)
{
	cl_object list[64];
	SIZE_T size = 0;
	UINT count, same;
	if (open_cl()->context_info(number, CONTEXT_DEVICES, sizeof list, list, &size) || !size)
		return FALSE;
	count = (UINT)(size / sizeof *list);
	same = adapter ? matching_devices(adapter, list, count) : devices_drawing(list, count);
	return same == count;
}

static BOOL suits_device(cl_object number, ID3D11Device *device)
{
	IDXGIAdapter *const adapter = adapter_of((IUnknown *)device);
	const BOOL fits = adapter && suits(number, adapter);
	if (adapter)
		IDXGIAdapter_Release(adapter);
	return fits;
}

static void add_context(context *self, cl_object number, UINT version)
{
	self->number = number;
	self->version = version;
	EnterCriticalSection(&lock);
	self->next = contexts;
	contexts = self;
	LeaveCriticalSection(&lock);
}

static int share_drawing(context *self, cl_object number, HGLRC given, HDC dc)
{
	BOOL fits = FALSE;
	self->home.given = given;
	self->home.dc = dc;
	if (enter_drawing(&self->home)) {
		fits = suits(number, NULL);
		leave_drawing(&self->home);
	}
	if (fits) {
		add_context(self, number, VERSION_GL);
		return 0;
	}
	close_drawing_home(&self->home);
	FREE(self);
	return INVALID_SHARE_GROUP;
}

/* A context the host made for a program that named a device of Direct3D with it, or a context of OpenGL and its device context. */
int WINAPI RavenShareContext(cl_object number, UINT version, IUnknown *given, HDC dc)
{
	context *const self = ALLOC(sizeof *self);
	IUnknown *ten = NULL;
	if (!self)
		return OUT_OF_HOST_MEMORY;
	if (version == VERSION_GL)
		return share_drawing(self, number, (HGLRC)given, dc);
	/* DXVK's devices answer for both versions. */
	if ((version == 10 && FAILED(IUnknown_QueryInterface(given, &IID_ID3D10Device, (void **)&ten))) ||
		FAILED(IUnknown_QueryInterface(given, &IID_ID3D11Device, (void **)&self->device)) || !suits_device(number, self->device)) {
		if (self->device)
			ID3D11Device_Release(self->device);
		if (ten)
			IUnknown_Release(ten);
		FREE(self);
		return ERROR_OF(version, INVALID_DEVICE);
	}
	if (ten)
		IUnknown_Release(ten);
	ID3D11Device_GetImmediateContext(self->device, &self->immediate);
	/* The program may draw on one thread while it acquires on another. */
	if (SUCCEEDED(ID3D11DeviceContext_QueryInterface(self->immediate, &IID_ID3D11Multithread, (void **)&self->guard)))
		ID3D11Multithread_SetMultithreadProtected(self->guard, TRUE);
	add_context(self, number, version);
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
	if (self->drawn)
		close_drawing(self->drawn);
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
		if (owner->immediate)
			ID3D11DeviceContext_Release(owner->immediate);
		if (owner->device)
			ID3D11Device_Release(owner->device);
		close_drawing_home(&owner->home);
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
	UINT type;
	SIZE_T width, height, depth, array, row, slice;
	UINT levels, samples;
	cl_object from;
} image_description;

/* The formats the specification has an image for. */
static const struct {
	DXGI_FORMAT direct;
	image_format compute;
} formats[] = {
	{DXGI_FORMAT_R32G32B32A32_FLOAT, {ORDER_RGBA, FLOAT32}}, {DXGI_FORMAT_R32G32B32A32_UINT, {ORDER_RGBA, UNSIGNED32}}, {DXGI_FORMAT_R32G32B32A32_SINT, {ORDER_RGBA, SIGNED32}},
	{DXGI_FORMAT_R16G16B16A16_FLOAT, {ORDER_RGBA, HALF}}, {DXGI_FORMAT_R16G16B16A16_UNORM, {ORDER_RGBA, UNORM16}}, {DXGI_FORMAT_R16G16B16A16_UINT, {ORDER_RGBA, UNSIGNED16}},
	{DXGI_FORMAT_R16G16B16A16_SNORM, {ORDER_RGBA, SNORM16}}, {DXGI_FORMAT_R16G16B16A16_SINT, {ORDER_RGBA, SIGNED16}}, {DXGI_FORMAT_B8G8R8A8_UNORM, {ORDER_BGRA, UNORM8}},
	{DXGI_FORMAT_R8G8B8A8_UNORM, {ORDER_RGBA, UNORM8}}, {DXGI_FORMAT_R8G8B8A8_UINT, {ORDER_RGBA, UNSIGNED8}}, {DXGI_FORMAT_R8G8B8A8_SNORM, {ORDER_RGBA, SNORM8}},
	{DXGI_FORMAT_R8G8B8A8_SINT, {ORDER_RGBA, SIGNED8}}, {DXGI_FORMAT_R32G32_FLOAT, {ORDER_RG, FLOAT32}}, {DXGI_FORMAT_R32G32_UINT, {ORDER_RG, UNSIGNED32}},
	{DXGI_FORMAT_R32G32_SINT, {ORDER_RG, SIGNED32}}, {DXGI_FORMAT_R16G16_FLOAT, {ORDER_RG, HALF}}, {DXGI_FORMAT_R16G16_UNORM, {ORDER_RG, UNORM16}},
	{DXGI_FORMAT_R16G16_UINT, {ORDER_RG, UNSIGNED16}}, {DXGI_FORMAT_R16G16_SNORM, {ORDER_RG, SNORM16}}, {DXGI_FORMAT_R16G16_SINT, {ORDER_RG, SIGNED16}},
	{DXGI_FORMAT_R8G8_UNORM, {ORDER_RG, UNORM8}}, {DXGI_FORMAT_R8G8_UINT, {ORDER_RG, UNSIGNED8}}, {DXGI_FORMAT_R8G8_SNORM, {ORDER_RG, SNORM8}},
	{DXGI_FORMAT_R8G8_SINT, {ORDER_RG, SIGNED8}}, {DXGI_FORMAT_R32_FLOAT, {ORDER_R, FLOAT32}}, {DXGI_FORMAT_R32_UINT, {ORDER_R, UNSIGNED32}},
	{DXGI_FORMAT_R32_SINT, {ORDER_R, SIGNED32}}, {DXGI_FORMAT_R16_FLOAT, {ORDER_R, HALF}}, {DXGI_FORMAT_R16_UNORM, {ORDER_R, UNORM16}},
	{DXGI_FORMAT_R16_UINT, {ORDER_R, UNSIGNED16}}, {DXGI_FORMAT_R16_SNORM, {ORDER_R, SNORM16}}, {DXGI_FORMAT_R16_SINT, {ORDER_R, SIGNED16}},
	{DXGI_FORMAT_R8_UNORM, {ORDER_R, UNORM8}}, {DXGI_FORMAT_R8_UINT, {ORDER_R, UNSIGNED8}}, {DXGI_FORMAT_R8_SNORM, {ORDER_R, SNORM8}}, {DXGI_FORMAT_R8_SINT, {ORDER_R, SIGNED8}},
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

/* OpenCL's own object of the same size and format, which the host then knows as a shared one. */
static int make_own(memory *self, ULONGLONG flags, UINT type, const image_format *format, void *resource)
{
	const compute *const cl = open_cl();
	int status = 0;
	if (self->picture) {
		const image_description about = {type, self->region[0], self->region[1], type == IMAGE_3D ? self->region[2] : 0,
			type == IMAGE_2D_ARRAY ? self->region[2] : 0};
		self->number = cl->make_image(self->context, flags, format, &about, NULL, &status);
		if (status == FORMAT_NOT_SUPPORTED)
			status = INVALID_FORMAT_DESCRIPTOR;
	} else
		self->number = cl->make_buffer(self->context, flags, self->region[0], NULL, &status);
	if (status)
		return status;
	self->unwritten = flags == MEM_READ_ONLY;
	RavenComputeShare(self->number, resource, self->part, self->version);
	self->next = memories;
	memories = self;
	return 0;
}

static BOOL known_flags(ULONGLONG flags) { return flags == MEM_READ_ONLY || flags == MEM_WRITE_ONLY || flags == MEM_READ_WRITE; }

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
	else if (!status && !known_flags(flags))
		status = INVALID_VALUE;
	if (!status) {
		self->part = part;
		self->version = version;
		self->context = number;
		ID3D11DeviceContext_AddRef(self->immediate = owner->immediate);
		if (owner->guard)
			ID3D11Multithread_AddRef(self->guard = owner->guard);
		if (!(status = open_resource(owner, self, given, kind)))
			status = measure(owner, self, kind, &format);
	}
	if (!status)
		status = make_own(self, flags, kind == D3D11_RESOURCE_DIMENSION_TEXTURE3D ? IMAGE_3D : IMAGE_2D, format, given);
	LeaveCriticalSection(&lock);
	if (error)
		*error = status;
	if (status && self)
		drop_memory(self);
	return status ? NULL : self->number;
}

static cl_object make_drawn(cl_object number, ULONGLONG flags, UINT target, int level, UINT name, int *error)
{
	memory *const self = ALLOC(sizeof *self);
	image_format format = {0};
	context *owner;
	int status = self ? 0 : OUT_OF_HOST_MEMORY;
	EnterCriticalSection(&lock);
	owner = find_context(number);
	if (!status && (!owner || owner->version != VERSION_GL))
		status = INVALID_CONTEXT;
	else if (!status && !known_flags(flags))
		status = INVALID_VALUE;
	else if (!status && !enter_drawing(&owner->home))
		status = OUT_OF_RESOURCES;
	else if (!status) {
		self->context = number;
		self->picture = target != 0;
		self->part = (UINT)level;
		status = open_drawing(target, level, name, &self->drawn, &format, self->region);
		leave_drawing(&owner->home);
		if (!status)
			status = make_own(self, flags, target == GL_TEXTURE_3D ? IMAGE_3D : target == GL_TEXTURE_2D_ARRAY ? IMAGE_2D_ARRAY : IMAGE_2D, &format,
				(void *)(ULONG_PTR)name);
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
	return self->picture ? open_cl()->move_image[way](queue, self->number, way == READ, origin, self->region, mapped->RowPitch,
		self->region[2] > 1 ? mapped->DepthPitch : 0, mapped->pData, 0, NULL, NULL) :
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

/* The same for an object of OpenGL, in its context. */
static int pass_drawn(cl_object queue, memory *self, BOOL acquire)
{
	const UINT pitch = (UINT)self->region[0] * drawing_pixel(self->drawn);
	D3D11_MAPPED_SUBRESOURCE bits = {drawing_bits(self->drawn), pitch, pitch * (UINT)self->region[1]};
	int status;
	if (acquire)
		return fetch_drawing(self->drawn) ? move(queue, self, WRITE, &bits) : OUT_OF_RESOURCES;
	if (self->unwritten || (status = move(queue, self, READ, &bits)))
		return self->unwritten ? 0 : status;
	return store_drawing(self->drawn) ? 0 : OUT_OF_RESOURCES;
}

static int check_objects(UINT version, cl_object queue, UINT count, const cl_object *list, BOOL acquire, context **out)
{
	cl_object owner = NULL;
	context *found;
	UINT index;
	if (open_cl()->queue_info(queue, QUEUE_CONTEXT, sizeof owner, &owner, NULL))
		return INVALID_QUEUE;
	if (!(found = find_context(owner)) || found->version != version)
		return INVALID_CONTEXT;
	*out = found;
	for (index = 0; index < count; ++index) {
		const memory *const self = find_memory(list[index], version);
		if (!self)
			return version == VERSION_GL ? INVALID_GL_OBJECT : INVALID_MEMORY;
		if (self->context != owner)
			return INVALID_CONTEXT;
		if (version != VERSION_GL && self->acquired == acquire)
			return ERROR_OF(version, acquire ? ALREADY_ACQUIRED : NOT_ACQUIRED);
	}
	return 0;
}

/* Moves what is listed one way, in the hands of the library whose objects they are. */
static int pass_all(context *owner, cl_object queue, UINT count, const cl_object *list, BOOL acquire)
{
	const BOOL drawn = owner->version == VERSION_GL;
	int status = 0;
	UINT index;
	if (drawn && !enter_drawing(&owner->home))
		return OUT_OF_RESOURCES;
	if (owner->guard)
		ID3D11Multithread_Enter(owner->guard);
	for (index = 0; !status && index < count; ++index) {
		memory *const self = find_memory(list[index], owner->version);
		if (!(status = drawn ? pass_drawn(queue, self, acquire) : acquire ? take_from_direct(queue, self) : give_to_direct(queue, self)))
			self->acquired = acquire;
	}
	if (!drawn && !acquire)
		ID3D11DeviceContext_Flush(owner->immediate);
	if (owner->guard)
		ID3D11Multithread_Leave(owner->guard);
	if (drawn)
		leave_drawing(&owner->home);
	return status;
}

static int pass(UINT version, cl_object queue, UINT count, const cl_object *list, UINT waits, const cl_object *wait, cl_object *event, BOOL acquire)
{
	const compute *const cl = open_cl();
	const UINT command = (version == VERSION_GL ? COMMAND_ACQUIRE_GL : COMMAND_ACQUIRE + (version == 11 ? 9 : 0)) + !acquire;
	context *owner;
	int status;
	if (!count != !list)
		return INVALID_VALUE;
	if (!waits != !wait)
		return INVALID_WAIT_LIST;
	if (!count)
		return 0;
	EnterCriticalSection(&lock);
	/* The commands before a release come to their end first, and those after an acquire wait for it, on any queue. */
	if (!(status = check_objects(version, queue, count, list, acquire, &owner)) && !(status = cl->barrier(queue, waits, wait, NULL)))
		status = pass_all(owner, queue, count, list, acquire);
	if (!status && !(status = cl->barrier(queue, 0, NULL, event)) && event)
		RavenComputeLabel(*event, command);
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

cl_object WINAPI clCreateFromGLBuffer(cl_object owner, ULONGLONG flags, UINT name, int *error)
{
	return make_drawn(owner, flags, GL_NONE, 0, name, error);
}

cl_object WINAPI clCreateFromGLRenderbuffer(cl_object owner, ULONGLONG flags, UINT name, int *error)
{
	return make_drawn(owner, flags, GL_RENDERBUFFER, 0, name, error);
}

cl_object WINAPI clCreateFromGLTexture(cl_object owner, ULONGLONG flags, UINT target, int level, UINT name, int *error)
{
	if (target != GL_NONE && target != GL_RENDERBUFFER)
		return make_drawn(owner, flags, target, level, name, error);
	if (error)
		*error = INVALID_VALUE;
	return NULL;
}

cl_object WINAPI clCreateFromGLTexture2D(cl_object owner, ULONGLONG flags, UINT target, int level, UINT name, int *error)
{
	return clCreateFromGLTexture(owner, flags, target, level, name, error);
}

cl_object WINAPI clCreateFromGLTexture3D(cl_object owner, ULONGLONG flags, UINT target, int level, UINT name, int *error)
{
	return clCreateFromGLTexture(owner, flags, target, level, name, error);
}

int WINAPI clEnqueueAcquireGLObjects(cl_object queue, UINT count, const cl_object *list, UINT waits, const cl_object *wait, cl_object *event)
{
	return pass(VERSION_GL, queue, count, list, waits, wait, event, TRUE);
}

int WINAPI clEnqueueReleaseGLObjects(cl_object queue, UINT count, const cl_object *list, UINT waits, const cl_object *wait, cl_object *event)
{
	return pass(VERSION_GL, queue, count, list, waits, wait, event, FALSE);
}

static BOOL describe(cl_object number, UINT *kind, UINT *name, UINT *target, UINT *level)
{
	const memory *self;
	EnterCriticalSection(&lock);
	if ((self = find_memory(number, VERSION_GL)))
		describe_drawing(self->drawn, kind, name, target, level);
	LeaveCriticalSection(&lock);
	return self != NULL;
}

int WINAPI clGetGLObjectInfo(cl_object number, UINT *kind, UINT *name)
{
	UINT about[4];
	if (!describe(number, &about[0], &about[1], &about[2], &about[3]))
		return INVALID_GL_OBJECT;
	if (kind)
		*kind = about[0];
	if (name)
		*name = about[1];
	return 0;
}

static int answer(const void *bytes, SIZE_T size, SIZE_T room, void *value, SIZE_T *needed)
{
	if ((value && room < size) || (!value && !needed))
		return INVALID_VALUE;
	if (value)
		memcpy(value, bytes, size);
	if (needed)
		*needed = size;
	return 0;
}

int WINAPI clGetGLTextureInfo(cl_object number, UINT what, SIZE_T room, void *value, SIZE_T *needed)
{
	UINT kind, name, about[2];
	const UINT one = 1;
	if (!describe(number, &kind, &name, &about[0], &about[1]) || about[0] == GL_NONE || about[0] == GL_RENDERBUFFER)
		return INVALID_GL_OBJECT;
	switch (what) {
	case 0x2004: return answer(&about[0], sizeof about[0], room, value, needed);
	case 0x2005: return answer(&about[1], sizeof about[1], room, value, needed);
	case 0x2012: return answer(&one, sizeof one, room, value, needed);
	}
	return INVALID_VALUE;
}

int WINAPI clGetGLContextInfoKHR(const INT_PTR *properties, UINT what, SIZE_T room, void *value, SIZE_T *needed)
{
	const compute *const cl = open_cl();
	drawing_home home = {0};
	cl_object platforms[8], found[64];
	UINT count = 0, index, total = 0, some;
	if (what != 0x2006 && what != 0x2007)
		return INVALID_VALUE;
	if (cl->platforms(ARRAYSIZE(platforms), platforms, &count))
		count = 0;
	for (; properties && *properties; properties += 2)
		if (properties[0] == 0x2008)
			home.given = (HGLRC)properties[1];
		else if (properties[0] == 0x200b)
			home.dc = (HDC)properties[1];
		else if (properties[0] == 0x1084 && properties[1]) {
			platforms[0] = (cl_object)properties[1];
			count = 1;
		}
	if (!home.given || !enter_drawing(&home)) {
		close_drawing_home(&home);
		return INVALID_SHARE_GROUP;
	}
	for (index = 0; index < min(count, ARRAYSIZE(platforms)); ++index)
		if (total < ARRAYSIZE(found) && !cl->devices(platforms[index], 0xffffffff, ARRAYSIZE(found) - total, found + total, &some))
			total += min(some, ARRAYSIZE(found) - total);
	total = devices_drawing(found, total);
	leave_drawing(&home);
	close_drawing_home(&home);
	return answer(found, (what == 0x2006 ? min(total, 1) : total) * sizeof *found, room, value, needed);
}
