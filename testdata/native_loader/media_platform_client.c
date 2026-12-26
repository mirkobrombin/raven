/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* The platform of Media Foundation: work queues, events, descriptors, attributes as bytes, the device manager and image buffers. With
 * --texture, the buffers over a Direct3D 11 texture. The exit code says which part went wrong. */
#define INITGUID
#define COBJMACROS
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <ole2.h>
#include <mfapi.h>
#include <mferror.h>
#include <mfidl.h>
#include <mfobjects.h>
#include <d3d11.h>

HRESULT WINAPI MFCreateCollection(IMFCollection **collection);

/* There is no C library here, and the compiler calls for these two. */
int memcmp(const void *left, const void *right, size_t size)
{
	const unsigned char *a = left, *b = right;
	for (; size; --size, ++a, ++b)
		if (*a != *b)
			return *a - *b;
	return 0;
}

void *memset(void *out, int value, size_t size)
{
	for (unsigned char *at = out; size; --size)
		*at++ = (unsigned char)value;
	return out;
}

static const GUID some_key = {0x5d1c0c1a, 0x7a35, 0x4f0e, {0x9b, 0x11, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06}};
static const GUID other_key = {0x5d1c0c1b, 0x7a35, 0x4f0e, {0x9b, 0x11, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06}};
static const GUID no_key;

/* A callback that notes the states it was called with. */
static HANDLE called;
static LONG calls;
static IUnknown *seen[8];
static HRESULT last_end;
static IMFMediaEventQueue *event_source;
static IMFMediaEvent *last_event;

static HRESULT WINAPI callback_query(IMFAsyncCallback *self, REFIID iid, void **out)
{
	*out = IsEqualGUID(iid, &IID_IUnknown) || IsEqualGUID(iid, &IID_IMFAsyncCallback) ? self : NULL;
	return *out ? S_OK : E_NOINTERFACE;
}

static ULONG WINAPI callback_reference(IMFAsyncCallback *self) { return 2; }
static ULONG WINAPI callback_release(IMFAsyncCallback *self) { return 1; }
static HRESULT WINAPI callback_parameters(IMFAsyncCallback *self, DWORD *flags, DWORD *queue) { return E_NOTIMPL; }

static HRESULT WINAPI callback_invoke(IMFAsyncCallback *self, IMFAsyncResult *result)
{
	const LONG number = InterlockedIncrement(&calls);
	if (number <= 8)
		seen[number - 1] = IMFAsyncResult_GetStateNoAddRef(result);
	if (event_source)
		last_end = IMFMediaEventQueue_EndGetEvent(event_source, result, &last_event);
	ReleaseSemaphore(called, 1, NULL);
	return S_OK;
}

static IMFAsyncCallbackVtbl callback_table = {callback_query, callback_reference, callback_release, callback_parameters, callback_invoke};
static IMFAsyncCallback callback = {&callback_table}, other_callback = {&callback_table};

static BOOL wait_calls(LONG count)
{
	while (count--)
		if (WaitForSingleObject(called, 5000) != WAIT_OBJECT_0)
			return FALSE;
	return TRUE;
}

static int try_queues(IUnknown *a, IUnknown *b, IUnknown *c)
{
	IMFAsyncResult *result;
	IUnknown *object;
	MFWORKITEM_KEY key;
	HANDLE event;
	DWORD queue, shared, again, task = 0;
	if (MFCreateAsyncResult(a, &callback, NULL, &result) || IMFAsyncResult_GetState(result, &object) != E_POINTER || IMFAsyncResult_GetObject(result, &object) || object != a)
		return 10;
	IUnknown_Release(object);
	IMFAsyncResult_SetStatus(result, E_ABORT);
	if (IMFAsyncResult_GetStatus(result) != E_ABORT || MFInvokeCallback(result) || !wait_calls(1))
		return 11;
	/* A queue of its own runs its items one after the other. */
	calls = 0;
	if (MFAllocateWorkQueue(&queue) || MFPutWorkItem(queue, &callback, a) || MFPutWorkItem(queue, &callback, b) || MFPutWorkItem(queue, &callback, c) || !wait_calls(3) ||
		seen[0] != a || seen[1] != b || seen[2] != c)
		return 12;
	if (MFUnlockWorkQueue(queue) || MFPutWorkItem(queue, &callback, a) != MF_E_INVALID_WORKQUEUE)
		return 13;
	const DWORD start = GetTickCount();
	if (MFScheduleWorkItem(&callback, b, -100, &key) || !wait_calls(1) || GetTickCount() - start < 80 || MFCancelWorkItem(key) != MF_E_NOT_FOUND)
		return 14;
	if (MFScheduleWorkItem(&callback, b, -60000, &key) || MFCancelWorkItem(key) || WaitForSingleObject(called, 50) != WAIT_TIMEOUT)
		return 15;
	event = CreateEventW(NULL, FALSE, FALSE, NULL);
	if (MFPutWaitingWorkItem(event, 0, result, &key) || WaitForSingleObject(called, 50) != WAIT_TIMEOUT || !SetEvent(event) || !wait_calls(1))
		return 16;
	if (MFLockSharedWorkQueue(L"Audio", 0, &task, &shared) || MFLockSharedWorkQueue(L"Audio", 0, &task, &again) || shared != again || MFUnlockWorkQueue(shared) || MFUnlockWorkQueue(shared))
		return 17;
	IMFAsyncResult_Release(result);
	return 0;
}

static int try_events(IUnknown *a, IUnknown *b)
{
	IMFMediaEvent *event;
	MediaEventType type;
	PROPVARIANT value;
	HRESULT status;
	if (MFCreateEventQueue(&event_source) || IMFMediaEventQueue_GetEvent(event_source, MF_EVENT_FLAG_NO_WAIT, &event) != MF_E_NO_EVENTS_AVAILABLE)
		return 20;
	PropVariantInit(&value);
	value.vt = VT_UI4;
	value.ulVal = 77;
	if (IMFMediaEventQueue_QueueEventParamVar(event_source, MESessionStarted, &some_key, S_FALSE, &value) || IMFMediaEventQueue_GetEvent(event_source, 0, &event) ||
		IMFMediaEvent_GetType(event, &type) || type != MESessionStarted || IMFMediaEvent_GetStatus(event, &status) || status != S_FALSE)
		return 21;
	value.vt = VT_EMPTY;
	if (IMFMediaEvent_GetValue(event, &value) || value.vt != VT_UI4 || value.ulVal != 77 || IMFMediaEvent_SetUINT32(event, &some_key, 5) || IMFMediaEvent_Release(event))
		return 22;
	if (IMFMediaEventQueue_BeginGetEvent(event_source, &callback, a) || IMFMediaEventQueue_BeginGetEvent(event_source, &callback, a) != MF_S_MULTIPLE_BEGIN ||
		IMFMediaEventQueue_BeginGetEvent(event_source, &callback, b) != MF_E_MULTIPLE_BEGIN || IMFMediaEventQueue_BeginGetEvent(event_source, &other_callback, a) != MF_E_MULTIPLE_SUBSCRIBERS ||
		IMFMediaEventQueue_GetEvent(event_source, MF_EVENT_FLAG_NO_WAIT, &event) != MF_E_MULTIPLE_SUBSCRIBERS)
		return 23;
	if (IMFMediaEventQueue_QueueEventParamUnk(event_source, MENewStream, &no_key, S_OK, a) || !wait_calls(1) || last_end || IMFMediaEvent_GetValue(last_event, &value) || value.vt != VT_UNKNOWN || value.punkVal != a)
		return 24;
	PropVariantClear(&value);
	IMFMediaEvent_Release(last_event);
	if (IMFMediaEventQueue_BeginGetEvent(event_source, &callback, a) || IMFMediaEventQueue_Shutdown(event_source) || !wait_calls(1) || last_end != MF_E_SHUTDOWN ||
		IMFMediaEventQueue_GetEvent(event_source, 0, &event) != MF_E_SHUTDOWN)
		return 25;
	IMFMediaEventQueue_Release(event_source);
	event_source = NULL;
	return 0;
}

static int try_descriptors(void)
{
	IMFMediaType *types[2], *type;
	IMFStreamDescriptor *stream, *found;
	IMFPresentationDescriptor *presentation, *clone;
	IMFMediaTypeHandler *handler;
	IMFCollection *list;
	IUnknown *element;
	WINBOOL selected;
	DWORD count, flags;
	UINT32 number;
	GUID major;
	MFCreateMediaType(&types[0]);
	MFCreateMediaType(&types[1]);
	for (int index = 0; index < 2; ++index) {
		IMFMediaType_SetGUID(types[index], &MF_MT_MAJOR_TYPE, &MFMediaType_Video);
		IMFMediaType_SetGUID(types[index], &MF_MT_SUBTYPE, index ? &MFVideoFormat_YUY2 : &MFVideoFormat_NV12);
	}
	if (IMFMediaType_IsEqual(types[0], types[1], &flags) != S_FALSE || flags != (MF_MEDIATYPE_EQUAL_MAJOR_TYPES | MF_MEDIATYPE_EQUAL_FORMAT_USER_DATA))
		return 30;
	if (MFCreateStreamDescriptor(3, 2, types, &stream) || IMFStreamDescriptor_GetMediaTypeHandler(stream, &handler) || IMFMediaTypeHandler_GetCurrentMediaType(handler, &type) != MF_E_NOT_INITIALIZED ||
		IMFMediaTypeHandler_GetMediaTypeByIndex(handler, 2, &type) != MF_E_NO_MORE_TYPES || IMFMediaTypeHandler_GetMajorType(handler, &major) || !IsEqualGUID(&major, &MFMediaType_Video))
		return 31;
	IMFMediaType_SetUINT32(types[1], &MF_MT_INTERLACE_MODE, 2);
	if (IMFMediaTypeHandler_IsMediaTypeSupported(handler, types[1], NULL) || IMFMediaTypeHandler_SetCurrentMediaType(handler, types[1]) || IMFMediaTypeHandler_GetCurrentMediaType(handler, &type) || type != types[1])
		return 32;
	IMFMediaType_Release(type);
	IMFMediaTypeHandler_Release(handler);
	if (MFCreatePresentationDescriptor(1, &stream, &presentation) || IMFPresentationDescriptor_SelectStream(presentation, 0) || IMFPresentationDescriptor_SetUINT32(presentation, &some_key, 9) ||
		IMFPresentationDescriptor_Clone(presentation, &clone) || IMFPresentationDescriptor_DeselectStream(presentation, 0) || IMFPresentationDescriptor_GetStreamDescriptorByIndex(clone, 0, &selected, &found) ||
		!selected || found != stream || IMFPresentationDescriptor_GetUINT32(clone, &some_key, &number) || number != 9)
		return 33;
	IMFStreamDescriptor_Release(found);
	IMFPresentationDescriptor_Release(presentation);
	IMFPresentationDescriptor_Release(clone);
	if (IMFStreamDescriptor_Release(stream) || MFCreateCollection(&list) || IMFCollection_AddElement(list, (IUnknown *)types[0]) || IMFCollection_InsertElementAt(list, 2, (IUnknown *)types[1]) ||
		IMFCollection_GetElementCount(list, &count) || count != 3 || IMFCollection_GetElement(list, 1, &element) != E_UNEXPECTED || IMFCollection_RemoveElement(list, 0, &element) || element != (IUnknown *)types[0])
		return 34;
	IUnknown_Release(element);
	IMFCollection_Release(list);
	return IMFMediaType_Release(types[0]) || IMFMediaType_Release(types[1]) ? 35 : 0;
}

static int try_bytes(IUnknown *a)
{
	static const UINT8 blob[5] = {1, 2, 3, 4, 5};
	IMFAttributes *from, *to;
	IMFMediaType *type, *wrapped, *back;
	IStream *stream;
	LARGE_INTEGER start = {{0}};
	WINBOOL same;
	UINT32 count, rate, base, size;
	UINT64 time;
	LONG stride;
	MFCreateAttributes(&from, 4);
	MFCreateAttributes(&to, 0);
	IMFAttributes_SetUINT32(from, &some_key, 11);
	IMFAttributes_SetDouble(from, &MF_MT_INTERLACE_MODE, 0.5);
	IMFAttributes_SetUINT64(from, &MF_MT_FRAME_SIZE, 1ull << 40);
	IMFAttributes_SetGUID(from, &MF_MT_SUBTYPE, &some_key);
	IMFAttributes_SetString(from, &MF_MT_MAJOR_TYPE, L"text");
	IMFAttributes_SetBlob(from, &MF_MT_USER_DATA, blob, sizeof blob);
	IMFAttributes_SetUnknown(from, &other_key, a);
	CreateStreamOnHGlobal(NULL, TRUE, &stream);
	if (MFSerializeAttributesToStream(from, 0, stream) || IStream_Seek(stream, start, STREAM_SEEK_SET, NULL) || MFDeserializeAttributesFromStream(to, 0, stream) || IMFAttributes_GetCount(to, &count) || count != 6)
		return 40;
	IMFAttributes_DeleteItem(from, &other_key);
	if (IMFAttributes_Compare(from, to, MF_ATTRIBUTES_MATCH_ALL_ITEMS, &same) || !same)
		return 41;
	IStream_Release(stream);
	IMFAttributes_Release(from);
	IMFAttributes_Release(to);
	MFCreateMediaType(&type);
	IMFMediaType_SetGUID(type, &MF_MT_MAJOR_TYPE, &MFMediaType_Audio);
	if (MFWrapMediaType(type, &MFMediaType_Protected, &some_key, &wrapped) || MFUnwrapMediaType(wrapped, &back) || IMFMediaType_Compare(type, (IMFAttributes *)back, MF_ATTRIBUTES_MATCH_ALL_ITEMS, &same) || !same)
		return 42;
	IMFMediaType_Release(type);
	IMFMediaType_Release(wrapped);
	IMFMediaType_Release(back);
	if (MFFrameRateToAverageTimePerFrame(30000, 1001, &time) || time != 333667 || MFFrameRateToAverageTimePerFrame(120, 2, &time) || time != 166667 || MFFrameRateToAverageTimePerFrame(100, 1, &time) || time != 100000)
		return 43;
	if (MFAverageTimePerFrameToFrameRate(417188, &rate, &base) || rate != 24000 || base != 1001 || MFAverageTimePerFrameToFrameRate(100000, &rate, &base) || rate != 100 || base != 1)
		return 44;
	if (MFGetStrideForBitmapInfoHeader(MFVideoFormat_RGB32.Data1, 10, &stride) || stride != -40 || MFGetStrideForBitmapInfoHeader(MFVideoFormat_NV12.Data1, 10, &stride) || stride != 10 ||
		MFCalculateImageSize(&MFVideoFormat_RGB24, 10, 2, &size) || size != 64 || MFCalculateImageSize(&MFVideoFormat_NV12, 10, 4, &size) || size != 60 || MFCalculateImageSize(&some_key, 1, 1, &size) != E_INVALIDARG)
		return 45;
	return 0;
}

static DWORD WINAPI lock_elsewhere(void *parameter)
{
	void **arguments = parameter;
	IUnknown *device;
	return (DWORD)IMFDXGIDeviceManager_LockDevice((IMFDXGIDeviceManager *)arguments[0], arguments[1], &IID_IUnknown, (void **)&device, FALSE);
}

/* Any object stands for the device here; the manager only hands it on. */
static int try_manager(IUnknown *a, IUnknown *b)
{
	IMFDXGIDeviceManager *manager;
	IUnknown *device;
	HANDLE handle, second, thread;
	DWORD code;
	UINT token;
	if (MFLockDXGIDeviceManager(&token, &manager) || IMFDXGIDeviceManager_OpenDeviceHandle(manager, &handle) != (HRESULT)0x80041000 || IMFDXGIDeviceManager_ResetDevice(manager, a, token + 1) != E_INVALIDARG ||
		IMFDXGIDeviceManager_ResetDevice(manager, a, token) || IMFDXGIDeviceManager_OpenDeviceHandle(manager, &handle) || IMFDXGIDeviceManager_OpenDeviceHandle(manager, &second) || handle == second)
		return 50;
	if (IMFDXGIDeviceManager_LockDevice(manager, handle, &IID_IUnknown, (void **)&device, FALSE) || device != a)
		return 51;
	IUnknown_Release(device);
	void *arguments[2] = {manager, second};
	thread = CreateThread(NULL, 0, lock_elsewhere, arguments, 0, NULL);
	if (WaitForSingleObject(thread, 5000) || !GetExitCodeThread(thread, &code) || code != 0x80041002)
		return 52;
	CloseHandle(thread);
	if (IMFDXGIDeviceManager_UnlockDevice(manager, handle, FALSE) || IMFDXGIDeviceManager_UnlockDevice(manager, handle, FALSE) != E_INVALIDARG || IMFDXGIDeviceManager_ResetDevice(manager, b, token) ||
		IMFDXGIDeviceManager_TestDevice(manager, handle) != (HRESULT)0x80041001 || IMFDXGIDeviceManager_CloseDeviceHandle(manager, handle) || IMFDXGIDeviceManager_TestDevice(manager, handle) != E_HANDLE)
		return 53;
	IMFDXGIDeviceManager_Release(manager);
	return MFUnlockDXGIDeviceManager() || MFUnlockDXGIDeviceManager() != E_UNEXPECTED ? 54 : 0;
}

/* Writes an image through its lines and reads it back without space between them, then the other way. */
static int try_image(IMFMediaBuffer *buffer, DWORD width, DWORD height, BOOL bottom_up)
{
	IMF2DBuffer2 *flat;
	BYTE *first, *start, *bytes;
	DWORD length, longest;
	LONG pitch;
	if (IMFMediaBuffer_QueryInterface(buffer, &IID_IMF2DBuffer2, (void **)&flat) || IMF2DBuffer2_Lock2DSize(flat, MF2DBuffer_LockFlags_Write, &first, &pitch, &start, &length))
		return 1;
	for (DWORD y = 0; y < height; ++y)
		for (DWORD x = 0; x < width * 4; ++x)
			first[(LONG)y * pitch + (LONG)x] = (BYTE)(y * 16 + x);
	if (IMFMediaBuffer_Lock(buffer, &bytes, NULL, NULL) != MF_E_INVALIDREQUEST || IMF2DBuffer2_Unlock2D(flat) || IMFMediaBuffer_Lock(buffer, &bytes, &longest, NULL) || longest != width * 4 * height)
		return 2;
	for (DWORD y = 0; y < height; ++y)
		for (DWORD x = 0; x < width * 4; ++x)
			if (bytes[(bottom_up ? height - 1 - y : y) * width * 4 + x] != (BYTE)(y * 16 + x))
				return 3;
	bytes[0] = 0xee;
	if (IMF2DBuffer2_Lock2D(flat, &first, &pitch) != MF_E_UNEXPECTED || IMFMediaBuffer_Unlock(buffer) || IMF2DBuffer2_Lock2DSize(flat, MF2DBuffer_LockFlags_Read, &first, &pitch, &start, &length) ||
		first[bottom_up ? (LONG)(height - 1) * pitch : 0] != 0xee || IMF2DBuffer2_Unlock2D(flat) || IMF2DBuffer2_Unlock2D(flat) != HRESULT_FROM_WIN32(ERROR_WAS_UNLOCKED))
		return 4;
	IMF2DBuffer2_Release(flat);
	return 0;
}

static int try_images(void)
{
	IMFMediaBuffer *buffer, *part;
	BYTE *whole, *inside;
	DWORD longest;
	int failed;
	if (MFCreate2DMediaBuffer(5, 3, MFVideoFormat_RGB32.Data1, FALSE, &buffer) || (failed = try_image(buffer, 5, 3, FALSE)) || IMFMediaBuffer_Release(buffer))
		return 60 + failed;
	if (MFCreate2DMediaBuffer(5, 3, MFVideoFormat_RGB32.Data1, TRUE, &buffer) || (failed = try_image(buffer, 5, 3, TRUE)) || IMFMediaBuffer_Release(buffer))
		return 65 + failed;
	if (MFCreateMemoryBuffer(100, &buffer) || MFCreateMediaBufferWrapper(buffer, 90, 11, &part) != E_INVALIDARG || MFCreateMediaBufferWrapper(buffer, 40, 20, &part) || IMFMediaBuffer_Lock(buffer, &whole, NULL, NULL) ||
		IMFMediaBuffer_Lock(part, &inside, &longest, NULL) || inside != whole + 40 || longest != 20)
		return 70;
	IMFMediaBuffer_Unlock(part);
	IMFMediaBuffer_Unlock(buffer);
	return IMFMediaBuffer_Release(part) || IMFMediaBuffer_Release(buffer) ? 71 : 0;
}

typedef HRESULT (WINAPI *create_d3d)(IDXGIAdapter *, D3D_DRIVER_TYPE, HMODULE, UINT, const D3D_FEATURE_LEVEL *, UINT, UINT, ID3D11Device **, D3D_FEATURE_LEVEL *, ID3D11DeviceContext **);

/* The same through a texture, the second of an array. */
static int try_texture(IUnknown *a)
{
	const D3D11_TEXTURE2D_DESC description = {16, 8, 1, 2, DXGI_FORMAT_B8G8R8A8_UNORM, {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_SHADER_RESOURCE, 0, 0};
	HMODULE library = LoadLibraryW(L"d3d11.dll");
	create_d3d create = library ? (create_d3d)GetProcAddress(library, "D3D11CreateDevice") : NULL;
	ID3D11Texture2D *texture, *found;
	ID3D11DeviceContext *context;
	ID3D11Device *device;
	IMFMediaBuffer *buffer;
	IMFDXGIBuffer *surface;
	IUnknown *object;
	UINT subresource;
	int failed;
	if (!create || create(NULL, D3D_DRIVER_TYPE_HARDWARE, NULL, D3D11_CREATE_DEVICE_BGRA_SUPPORT, NULL, 0, D3D11_SDK_VERSION, &device, NULL, &context) || ID3D11Device_CreateTexture2D(device, &description, NULL, &texture))
		return 80;
	if (MFCreateDXGISurfaceBuffer(&IID_IUnknown, (IUnknown *)texture, 1, FALSE, &buffer) != E_INVALIDARG || MFCreateDXGISurfaceBuffer(&IID_ID3D11Texture2D, (IUnknown *)texture, 2, FALSE, &buffer) != E_INVALIDARG ||
		MFCreateDXGISurfaceBuffer(&IID_ID3D11Texture2D, (IUnknown *)texture, 1, FALSE, &buffer))
		return 81;
	if ((failed = try_image(buffer, 16, 8, FALSE)))
		return 81 + failed;
	if (IMFMediaBuffer_QueryInterface(buffer, &IID_IMFDXGIBuffer, (void **)&surface) || IMFDXGIBuffer_GetResource(surface, &IID_ID3D11Texture2D, (void **)&found) || found != texture ||
		IMFDXGIBuffer_GetSubresourceIndex(surface, &subresource) || subresource != 1)
		return 86;
	if (IMFDXGIBuffer_GetUnknown(surface, &some_key, &IID_IUnknown, (void **)&object) != MF_E_NOT_FOUND || IMFDXGIBuffer_SetUnknown(surface, &some_key, a) ||
		IMFDXGIBuffer_SetUnknown(surface, &some_key, a) != HRESULT_FROM_WIN32(ERROR_OBJECT_ALREADY_EXISTS) || IMFDXGIBuffer_GetUnknown(surface, &some_key, &IID_IUnknown, (void **)&object) || object != a)
		return 87;
	return 0;
}

int raven_entry(void)
{
	IMFAttributes *marks[3];
	IUnknown *a, *b, *c;
	int failed;
	if (MFPutWorkItem(MFASYNC_CALLBACK_QUEUE_STANDARD, &callback, NULL) != MF_E_SHUTDOWN)
		return 1;
	if (CoInitializeEx(NULL, COINIT_MULTITHREADED) || MFStartup(MF_VERSION, MFSTARTUP_FULL))
		return 2;
	called = CreateSemaphoreW(NULL, 0, 100, NULL);
	for (int index = 0; index < 3; ++index)
		if (MFCreateAttributes(&marks[index], 0))
			return 3;
	a = (IUnknown *)marks[0];
	b = (IUnknown *)marks[1];
	c = (IUnknown *)marks[2];
	for (const WCHAR *line = GetCommandLineW(); *line; ++line)
		if (line[0] == L'-' && line[1] == L'-' && line[2] == L't')
			return try_texture(a);
	if ((failed = try_queues(a, b, c)) || (failed = try_events(a, b)) || (failed = try_descriptors()) || (failed = try_bytes(a)) || (failed = try_manager(a, b)) || (failed = try_images()))
		return failed;
	const MFTIME before = MFGetSystemTime();
	Sleep(20);
	const MFTIME passed = MFGetSystemTime() - before;
	if (passed < 150000 || passed > 50000000)
		return 4;
	return MFShutdown() ? 5 : 0;
}
