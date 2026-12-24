/* The parts of evr.dll by themselves: the mixer turns pictures into colours and scales them, samples tell when they are free, the allocator
 * hands them out again, and the renderer takes only parts for one device. The exit code is the line of the first check that failed. */
#define INITGUID
#define COBJMACROS
#include <windows.h>
#include <cguid.h>
#include <d3d9.h>
#include <mfapi.h>
#include <mferror.h>
#include <mfidl.h>
#include <mftransform.h>
#include <evr.h>

#define CHECK(condition) do { if (!(condition)) return __LINE__; } while (0)

static HRESULT (WINAPI *make_mixer)(IUnknown *, REFIID, REFIID, void **);
static HRESULT (WINAPI *make_presenter)(IUnknown *, REFIID, REFIID, void **);
static HRESULT (WINAPI *make_renderer)(REFIID, void **);
static HRESULT (WINAPI *make_sample)(IUnknown *, IMFSample **);
static HRESULT (WINAPI *make_allocator)(REFIID, void **);

static int make_type(const GUID *subtype, UINT32 width, UINT32 height, IMFMediaType **out)
{
	CHECK(MFCreateMediaType(out) == S_OK);
	IMFMediaType_SetGUID(*out, &MF_MT_MAJOR_TYPE, &MFMediaType_Video);
	IMFMediaType_SetGUID(*out, &MF_MT_SUBTYPE, subtype);
	IMFMediaType_SetUINT64(*out, &MF_MT_FRAME_SIZE, (UINT64)width << 32 | height);
	return 0;
}

static BOOL alike(DWORD pixel, int red, int green, int blue)
{
	const int r = (int)(pixel >> 16 & 255) - red, g = (int)(pixel >> 8 & 255) - green, b = (int)(pixel & 255) - blue;
	return r >= -4 && r <= 4 && g >= -4 && g <= 4 && b >= -4 && b <= 4;
}

/* Columns of light and dark in the upper half, red in the lower one. */
static const BYTE nv12[] = {235, 16, 235, 16, 235, 16, 235, 16, 81, 81, 81, 81, 81, 81, 81, 81, 128, 128, 128, 128, 90, 240, 90, 240};

static int check_mixer(void)
{
	IMFTransform *mixer;
	IMFMediaType *in, *out;
	IMFMediaBuffer *buffer;
	IMFSample *from, *to;
	MFT_OUTPUT_DATA_BUFFER data = {0};
	MFT_OUTPUT_STREAM_INFO info;
	DWORD flags;
	UINT64 size;
	BYTE *bytes;
	int line, index;
	CHECK(make_mixer(NULL, &IID_IMFTransform, &IID_IMFTransform, (void **)&mixer) == E_INVALIDARG);
	CHECK(make_mixer(NULL, &IID_IDirect3DDevice9, &IID_IMFTransform, (void **)&mixer) == S_OK);
	CHECK(IMFTransform_GetOutputAvailableType(mixer, 0, 0, &out) == MF_E_TRANSFORM_TYPE_NOT_SET);
	if ((line = make_type(&MFVideoFormat_NV12, 4, 4, &in)))
		return line;
	CHECK(IMFTransform_SetInputType(mixer, 0, in, 0) == S_OK);
	CHECK(IMFTransform_GetOutputAvailableType(mixer, 0, 0, &out) == S_OK);
	CHECK(IMFMediaType_GetUINT64(out, &MF_MT_FRAME_SIZE, &size) == S_OK && size == ((UINT64)4 << 32 | 4));
	CHECK(IMFTransform_SetOutputType(mixer, 0, out, 0) == S_OK);
	CHECK(IMFTransform_GetOutputStreamInfo(mixer, 0, &info) == S_OK && info.cbSize == 64);
	CHECK(MFCreateMemoryBuffer(sizeof nv12, &buffer) == S_OK && IMFMediaBuffer_Lock(buffer, &bytes, NULL, NULL) == S_OK);
	for (index = 0; index < (int)sizeof nv12; ++index)
		bytes[index] = nv12[index];
	IMFMediaBuffer_Unlock(buffer);
	IMFMediaBuffer_SetCurrentLength(buffer, sizeof nv12);
	CHECK(MFCreateSample(&from) == S_OK && IMFSample_AddBuffer(from, buffer) == S_OK && IMFSample_SetSampleTime(from, 777) == S_OK);
	IMFMediaBuffer_Release(buffer);
	CHECK(MFCreateMemoryBuffer(64, &buffer) == S_OK && make_sample(NULL, &to) == S_OK && IMFSample_AddBuffer(to, buffer) == S_OK);
	data.pSample = to;
	CHECK(IMFTransform_ProcessOutput(mixer, 0, 1, &data, &flags) == MF_E_TRANSFORM_NEED_MORE_INPUT);
	CHECK(IMFTransform_ProcessInput(mixer, 0, from, 0) == S_OK && IMFTransform_ProcessInput(mixer, 0, from, 0) == MF_E_NOTACCEPTING);
	CHECK(IMFTransform_ProcessOutput(mixer, 0, 1, &data, &flags) == S_OK);
	CHECK(IMFMediaBuffer_Lock(buffer, &bytes, NULL, NULL) == S_OK);
	CHECK(alike(((DWORD *)bytes)[0], 255, 255, 255) && alike(((DWORD *)bytes)[5], 0, 0, 0) && alike(((DWORD *)bytes)[14], 254, 0, 0));
	IMFMediaBuffer_Unlock(buffer);
	/* The last picture comes again only to who names a time. */
	CHECK(IMFTransform_ProcessOutput(mixer, 0, 1, &data, &flags) == MF_E_TRANSFORM_NEED_MORE_INPUT);
	{
		IMFDesiredSample *desired;
		LONGLONG time, duration;
		CHECK(IMFSample_QueryInterface(to, &IID_IMFDesiredSample, (void **)&desired) == S_OK);
		CHECK(IMFDesiredSample_GetDesiredSampleTimeAndDuration(desired, &time, &duration) == MF_E_NOT_AVAILABLE);
		IMFDesiredSample_SetDesiredSampleTimeAndDuration(desired, 777, 1);
		CHECK(IMFTransform_ProcessOutput(mixer, 0, 1, &data, &flags) == S_OK);
		CHECK(IMFSample_GetSampleTime(to, &time) == S_OK && time == 777);
		IMFDesiredSample_Clear(desired);
		IMFDesiredSample_Release(desired);
	}
	IMFMediaBuffer_Release(buffer);
	IMFSample_Release(from);
	IMFSample_Release(to);
	IMFMediaType_Release(in);
	IMFMediaType_Release(out);
	CHECK(IMFTransform_Release(mixer) == 0);
	return 0;
}

static int check_allocator(void)
{
	IMFVideoSampleAllocator *allocator;
	IMFVideoSampleAllocatorCallback *notices;
	IMFMediaType *type;
	IMFSample *first, *second, *third;
	LONG free = 0;
	int line, tries;
	CHECK(make_allocator(&IID_IMFVideoSampleAllocator, (void **)&allocator) == S_OK);
	CHECK(IMFVideoSampleAllocator_QueryInterface(allocator, &IID_IMFVideoSampleAllocatorCallback, (void **)&notices) == S_OK);
	CHECK(IMFVideoSampleAllocator_AllocateSample(allocator, &first) == MF_E_NOT_INITIALIZED);
	if ((line = make_type(&MFVideoFormat_RGB32, 8, 8, &type)))
		return line;
	CHECK(IMFVideoSampleAllocator_InitializeSampleAllocator(allocator, 2, type) == S_OK);
	CHECK(IMFVideoSampleAllocatorCallback_GetFreeSampleCount(notices, &free) == S_OK && free == 2);
	CHECK(IMFVideoSampleAllocator_AllocateSample(allocator, &first) == S_OK && IMFVideoSampleAllocator_AllocateSample(allocator, &second) == S_OK);
	CHECK(IMFVideoSampleAllocator_AllocateSample(allocator, &third) == MF_E_SAMPLEALLOCATOR_EMPTY);
	IMFSample_Release(second);
	free = 0;
	for (tries = 0; tries < 200 && !free; ++tries) {
		Sleep(10);
		IMFVideoSampleAllocatorCallback_GetFreeSampleCount(notices, &free);
	}
	CHECK(free == 1 && IMFVideoSampleAllocator_AllocateSample(allocator, &third) == S_OK && third == second);
	IMFSample_Release(third);
	IMFSample_Release(first);
	IMFMediaType_Release(type);
	IMFVideoSampleAllocatorCallback_Release(notices);
	IMFVideoSampleAllocator_Release(allocator);
	return 0;
}

static int check_renderer(void)
{
	IMFVideoRenderer *renderer;
	IMFVideoPresenter *presenter;
	IMFMediaSink *sink;
	IMFGetService *services;
	IMFVideoDisplayControl *control;
	MFVideoNormalizedRect source = {0, 0, 2, 1};
	DWORD traits, mode;
	CHECK(make_presenter(NULL, &IID_IDirect3DDevice9, &IID_IMFVideoPresenter, (void **)&presenter) == S_OK);
	CHECK(make_renderer(&IID_IMFVideoRenderer, (void **)&renderer) == S_OK);
	CHECK(IMFVideoRenderer_InitializeRenderer(renderer, NULL, presenter) == S_OK);
	CHECK(IMFVideoRenderer_QueryInterface(renderer, &IID_IMFMediaSink, (void **)&sink) == S_OK);
	CHECK(IMFMediaSink_GetCharacteristics(sink, &traits) == S_OK && traits & MEDIASINK_CAN_PREROLL);
	CHECK(IMFMediaSink_QueryInterface(sink, &IID_IMFGetService, (void **)&services) == S_OK);
	CHECK(IMFGetService_GetService(services, &MR_VIDEO_RENDER_SERVICE, &IID_IMFVideoDisplayControl, (void **)&control) == S_OK);
	CHECK(IMFVideoDisplayControl_GetAspectRatioMode(control, &mode) == S_OK && mode & MFVideoARMode_PreservePicture);
	CHECK(IMFVideoDisplayControl_SetVideoPosition(control, NULL, NULL) == E_POINTER);
	CHECK(IMFVideoDisplayControl_SetVideoPosition(control, &source, NULL) == E_INVALIDARG);
	CHECK(IMFVideoDisplayControl_SetVideoWindow(control, NULL) == E_INVALIDARG);
	IMFVideoDisplayControl_Release(control);
	IMFGetService_Release(services);
	CHECK(IMFMediaSink_Shutdown(sink) == S_OK && IMFMediaSink_Shutdown(sink) == MF_E_SHUTDOWN);
	IMFMediaSink_Release(sink);
	/* Nothing is left that holds the renderer or its presenter. */
	CHECK(IMFVideoRenderer_Release(renderer) == 0 && IMFVideoPresenter_Release(presenter) == 0);
	return 0;
}

#define FIND(name, to) CHECK((to = (__typeof__(to))(void *)GetProcAddress(library, name)))

int raven_entry(void)
{
	HMODULE library;
	int line;
	CHECK(SUCCEEDED(CoInitializeEx(NULL, COINIT_MULTITHREADED)) && MFStartup(MF_VERSION, MFSTARTUP_FULL) == S_OK);
	CHECK((library = LoadLibraryW(L"evr.dll")));
	FIND("MFCreateVideoMixer", make_mixer);
	FIND("MFCreateVideoPresenter", make_presenter);
	FIND("MFCreateVideoRenderer", make_renderer);
	FIND("MFCreateVideoSampleFromSurface", make_sample);
	FIND("MFCreateVideoSampleAllocator", make_allocator);
	if ((line = check_mixer()) || (line = check_allocator()) || (line = check_renderer()))
		return line;
	CHECK(MFShutdown() == S_OK);
	return 0;
}
