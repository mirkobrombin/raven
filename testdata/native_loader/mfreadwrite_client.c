#define COBJMACROS
#define INITGUID
#include <windows.h>
#include <cguid.h>
#include <mfapi.h>
#include <mferror.h>
#include <mfidl.h>
#include <mfreadwrite.h>

/* A film of one second, 64x48 at 10 pictures a second with mono sound, whose path is the last word of the command line, read through the
 * source reader of mfreadwrite.dll: what it says of its streams, its pictures and its sound decoded, from a later time, and with a callback.
 * The exit code is the line of the first check that failed. */
#define CHECK(condition) do { if (!(condition)) return __LINE__; } while (0)

enum { PICTURES = 10, TENTH = 1000000 };

struct listener {
	IMFSourceReaderCallback face;
	HANDLE done;
	IMFSourceReader *reader;
	volatile LONG pictures, ends, flushes;
	HRESULT status;
};

static HRESULT WINAPI query(IMFSourceReaderCallback *self, REFIID iid, void **out)
{
	*out = IsEqualGUID(iid, &IID_IUnknown) || IsEqualGUID(iid, &IID_IMFSourceReaderCallback) ? self : NULL;
	return *out ? S_OK : E_NOINTERFACE;
}

static ULONG WINAPI reference(IMFSourceReaderCallback *self) { return 2; }
static ULONG WINAPI release(IMFSourceReaderCallback *self) { return 1; }

static HRESULT WINAPI on_sample(IMFSourceReaderCallback *self, HRESULT status, DWORD index, DWORD flags, LONGLONG time, IMFSample *sample)
{
	struct listener *const listener = (struct listener *)self;
	if (FAILED(status))
		listener->status = status;
	if (sample)
		InterlockedIncrement(&listener->pictures);
	if (FAILED(status) || flags & (MF_SOURCE_READERF_ENDOFSTREAM | MF_SOURCE_READERF_ERROR)) {
		InterlockedIncrement(&listener->ends);
		SetEvent(listener->done);
	} else {
		IMFSourceReader_ReadSample(listener->reader, (DWORD)MF_SOURCE_READER_FIRST_VIDEO_STREAM, 0, NULL, NULL, NULL, NULL);
	}
	return S_OK;
}

static HRESULT WINAPI on_flush(IMFSourceReaderCallback *self, DWORD index)
{
	InterlockedIncrement(&((struct listener *)self)->flushes);
	SetEvent(((struct listener *)self)->done);
	return S_OK;
}

static HRESULT WINAPI on_event(IMFSourceReaderCallback *self, DWORD index, IMFMediaEvent *event) { return S_OK; }

static IMFSourceReaderCallbackVtbl listener_table = {query, reference, release, on_sample, on_flush, on_event};

static HRESULT set_type(IMFSourceReader *reader, DWORD index, const GUID *major, const GUID *subtype)
{
	IMFMediaType *type;
	HRESULT status = MFCreateMediaType(&type);
	if (FAILED(status))
		return status;
	IMFMediaType_SetGUID(type, &MF_MT_MAJOR_TYPE, major);
	IMFMediaType_SetGUID(type, &MF_MT_SUBTYPE, subtype);
	status = IMFSourceReader_SetCurrentMediaType(reader, index, NULL, type);
	IMFMediaType_Release(type);
	return status;
}

static int check_types(IMFSourceReader *reader)
{
	const DWORD video = (DWORD)MF_SOURCE_READER_FIRST_VIDEO_STREAM, sound = (DWORD)MF_SOURCE_READER_FIRST_AUDIO_STREAM;
	IMFMediaType *type;
	PROPVARIANT value;
	UINT64 size;
	UINT32 number;
	GUID major;
	CHECK(IMFSourceReader_GetNativeMediaType(reader, video, 0, &type) == S_OK);
	CHECK(IMFMediaType_GetMajorType(type, &major) == S_OK && IsEqualGUID(&major, &MFMediaType_Video));
	CHECK(IMFMediaType_GetUINT64(type, &MF_MT_FRAME_SIZE, &size) == S_OK && size == ((UINT64)64 << 32 | 48));
	IMFMediaType_Release(type);
	CHECK(IMFSourceReader_GetNativeMediaType(reader, video, 1, &type) == MF_E_NO_MORE_TYPES);
	CHECK(IMFSourceReader_GetNativeMediaType(reader, 9, 0, &type) == MF_E_INVALIDSTREAMNUMBER);
	CHECK(set_type(reader, video, &MFMediaType_Audio, &MFAudioFormat_PCM) != S_OK);
	CHECK(set_type(reader, video, &MFMediaType_Video, &MFVideoFormat_RGB32) == S_OK);
	CHECK(set_type(reader, sound, &MFMediaType_Audio, &MFAudioFormat_PCM) == S_OK);
	CHECK(IMFSourceReader_GetCurrentMediaType(reader, sound, &type) == S_OK);
	CHECK(IMFMediaType_GetUINT32(type, &MF_MT_AUDIO_SAMPLES_PER_SECOND, &number) == S_OK && number == 44100);
	CHECK(IMFMediaType_GetUINT32(type, &MF_MT_AUDIO_BLOCK_ALIGNMENT, &number) == S_OK && number == 2);
	IMFMediaType_Release(type);
	CHECK(IMFSourceReader_GetPresentationAttribute(reader, (DWORD)MF_SOURCE_READER_MEDIASOURCE, &MF_PD_DURATION, &value) == S_OK);
	CHECK(value.vt == VT_UI8 && value.uhVal.QuadPart >= 9 * TENTH && value.uhVal.QuadPart <= 12 * TENTH);
	return 0;
}
