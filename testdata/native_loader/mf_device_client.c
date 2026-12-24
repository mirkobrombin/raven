/* The capture devices mf.dll finds: no cameras, and the microphone, opened and heard through its media source. */
#define INITGUID
#define COBJMACROS
#include <windows.h>
#include <cguid.h>
#include <mfapi.h>
#include <mferror.h>
#include <mfidl.h>

#define CHECK(condition) do { if (!(condition)) return __LINE__; } while (0)

static HRESULT find(const GUID *kind, IMFActivate ***devices, UINT32 *count)
{
	IMFAttributes *wanted;
	HRESULT status = MFCreateAttributes(&wanted, 1);
	if (FAILED(status))
		return status;
	if (kind)
		IMFAttributes_SetGUID(wanted, &MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE, kind);
	status = MFEnumDeviceSources(wanted, devices, count);
	IMFAttributes_Release(wanted);
	return status;
}

static MediaEventType next_event(IMFMediaEventGenerator *from, PROPVARIANT *value)
{
	IMFMediaEvent *event;
	MediaEventType type = MEUnknown;
	PropVariantInit(value);
	if (IMFMediaEventGenerator_GetEvent(from, 0, &event) != S_OK)
		return MEError;
	IMFMediaEvent_GetType(event, &type);
	IMFMediaEvent_GetValue(event, value);
	IMFMediaEvent_Release(event);
	return type;
}

/* Three packets of sound, each asked for with the same token and later than the one before. */
static int check_sound(IMFMediaStream *stream, IUnknown *token)
{
	LONGLONG last = -1;
	int round;
	for (round = 0; round < 3; ++round) {
		PROPVARIANT value;
		IMFSample *sample;
		IUnknown *given;
		LONGLONG time, duration;
		DWORD length;
		CHECK(IMFMediaStream_RequestSample(stream, token) == S_OK);
		CHECK(next_event((IMFMediaEventGenerator *)stream, &value) == MEMediaSample && value.vt == VT_UNKNOWN);
		CHECK(IUnknown_QueryInterface(value.punkVal, &IID_IMFSample, (void **)&sample) == S_OK);
		PropVariantClear(&value);
		CHECK(IMFSample_GetSampleTime(sample, &time) == S_OK && time > last);
		CHECK(IMFSample_GetSampleDuration(sample, &duration) == S_OK && duration > 0);
		CHECK(IMFSample_GetTotalLength(sample, &length) == S_OK && length);
		CHECK(IMFSample_GetUnknown(sample, &MFSampleExtension_Token, &IID_IUnknown, (void **)&given) == S_OK && given == token);
		IUnknown_Release(given);
		IMFSample_Release(sample);
		last = time;
	}
	return 0;
}

static int check_source(IMFMediaSource *source, IUnknown *token)
{
	IMFPresentationDescriptor *presentation;
	IMFMediaStream *stream;
	PROPVARIANT value;
	DWORD traits;
	int line;
	PropVariantInit(&value);
	CHECK(IMFMediaSource_GetCharacteristics(source, &traits) == S_OK && traits & MFMEDIASOURCE_IS_LIVE);
	CHECK(IMFMediaSource_CreatePresentationDescriptor(source, &presentation) == S_OK);
	CHECK(IMFMediaSource_Pause(source) == MF_E_INVALID_STATE_TRANSITION);
	CHECK(IMFMediaSource_Start(source, presentation, NULL, &value) == S_OK);
	CHECK(next_event((IMFMediaEventGenerator *)source, &value) == MENewStream && value.vt == VT_UNKNOWN);
	CHECK(IUnknown_QueryInterface(value.punkVal, &IID_IMFMediaStream, (void **)&stream) == S_OK);
	PropVariantClear(&value);
	CHECK(next_event((IMFMediaEventGenerator *)source, &value) == MESourceStarted);
	CHECK(next_event((IMFMediaEventGenerator *)stream, &value) == MEStreamStarted);
	if ((line = check_sound(stream, token)))
		return line;
	CHECK(IMFMediaSource_Stop(source) == S_OK);
	CHECK(next_event((IMFMediaEventGenerator *)source, &value) == MESourceStopped);
	CHECK(IMFMediaStream_RequestSample(stream, NULL) == MF_E_INVALIDREQUEST);
	IMFPresentationDescriptor_Release(presentation);
	IMFMediaStream_Release(stream);
	return 0;
}

static int check_microphone(void)
{
	IMFActivate **devices;
	IMFMediaSource *source, *again;
	DWORD traits;
	UINT32 count, index, length;
	WCHAR *name;
	int line;
	CHECK(find(&MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_AUDCAP_GUID, &devices, &count) == S_OK && count);
	CHECK(IMFActivate_GetAllocatedString(devices[0], &MF_DEVSOURCE_ATTRIBUTE_FRIENDLY_NAME, &name, &length) == S_OK && length);
	CoTaskMemFree(name);
	CHECK(IMFActivate_GetAllocatedString(devices[0], &MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_AUDCAP_ENDPOINT_ID, &name, &length) == S_OK && length);
	CoTaskMemFree(name);
	CHECK(IMFActivate_ActivateObject(devices[0], &IID_IMFMediaSource, (void **)&source) == S_OK);
	CHECK(IMFActivate_ActivateObject(devices[0], &IID_IMFMediaSource, (void **)&again) == S_OK && again == source);
	IMFMediaSource_Release(again);
	if ((line = check_source(source, (IUnknown *)devices[0])))
		return line;
	CHECK(IMFActivate_ShutdownObject(devices[0]) == S_OK);
	CHECK(IMFMediaSource_GetCharacteristics(source, &traits) == MF_E_SHUTDOWN);
	IMFMediaSource_Release(source);
	for (index = 0; index < count; ++index)
		IMFActivate_Release(devices[index]);
	CoTaskMemFree(devices);
	return 0;
}

int raven_entry(void)
{
	IMFSourceResolver *resolver;
	IMFActivate **devices;
	PROPVARIANT names;
	UINT32 count = 7;
	int line;
	CHECK(SUCCEEDED(CoInitializeEx(NULL, COINIT_MULTITHREADED)) && MFStartup(MF_VERSION, MFSTARTUP_FULL) == S_OK);
	CHECK(find(NULL, &devices, &count) == MF_E_ATTRIBUTENOTFOUND);
	CHECK(find(&MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_GUID, &devices, &count) == S_OK && !count && !devices);
	if ((line = check_microphone()))
		return line;
	CHECK(MFGetSupportedSchemes(&names) == S_OK && names.vt == (VT_VECTOR | VT_LPWSTR) && names.calpwstr.cElems);
	PropVariantClear(&names);
	CHECK(MFCreateSourceResolver(&resolver) == S_OK);
	IMFSourceResolver_Release(resolver);
	CHECK(MFShutdown() == S_OK);
	return 0;
}
