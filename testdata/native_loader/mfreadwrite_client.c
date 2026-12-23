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

/* The pictures from here to the end; -1 when one is not a whole picture. */
static int read_pictures(IMFSourceReader *reader, LONGLONG *first)
{
	int count = 0;
	for (;;) {
		DWORD actual, flags, length;
		LONGLONG time;
		IMFSample *sample;
		if (FAILED(IMFSourceReader_ReadSample(reader, (DWORD)MF_SOURCE_READER_FIRST_VIDEO_STREAM, 0, &actual, &flags, &time, &sample)))
			return -1;
		if (flags & MF_SOURCE_READERF_ENDOFSTREAM)
			return count;
		if (!sample || FAILED(IMFSample_GetTotalLength(sample, &length)) || length != 64 * 48 * 4)
			return -1;
		IMFSample_Release(sample);
		if (!count++)
			*first = time;
	}
}

static int check_reading(const WCHAR *path)
{
	IMFSourceReader *reader;
	PROPVARIANT position = {0};
	LONGLONG first;
	DWORD actual, flags, length, bytes = 0;
	int line;
	CHECK(MFCreateSourceReaderFromURL(path, NULL, &reader) == S_OK);
	if ((line = check_types(reader)))
		return line;
	CHECK(read_pictures(reader, &first) == PICTURES && !first);
	/* The sound was not read meanwhile and is all there. */
	for (;;) {
		LONGLONG time;
		IMFSample *sample;
		CHECK(IMFSourceReader_ReadSample(reader, (DWORD)MF_SOURCE_READER_FIRST_AUDIO_STREAM, 0, &actual, &flags, &time, &sample) == S_OK);
		if (flags & MF_SOURCE_READERF_ENDOFSTREAM)
			break;
		CHECK(sample && IMFSample_GetTotalLength(sample, &length) == S_OK);
		bytes += length;
		IMFSample_Release(sample);
	}
	CHECK(bytes >= 44100 * 2 * 9 / 10 && bytes <= 44100 * 2 * 12 / 10);
	/* From a later time the first picture is the one a decoder can start at, at the latest the one of that time. */
	position.vt = VT_I8;
	position.hVal.QuadPart = 5 * TENTH;
	CHECK(IMFSourceReader_SetCurrentPosition(reader, &GUID_NULL, &position) == S_OK);
	CHECK(read_pictures(reader, &first) >= 5 && first <= 5 * TENTH);
	IMFSourceReader_Release(reader);
	return 0;
}

static int check_callback(const WCHAR *path)
{
	struct listener listener = {{&listener_table}};
	IMFAttributes *attributes;
	DWORD flags;
	listener.done = CreateEventW(NULL, FALSE, FALSE, NULL);
	CHECK(MFCreateAttributes(&attributes, 1) == S_OK);
	IMFAttributes_SetUnknown(attributes, &MF_SOURCE_READER_ASYNC_CALLBACK, (IUnknown *)&listener.face);
	CHECK(MFCreateSourceReaderFromURL(path, attributes, &listener.reader) == S_OK);
	IMFAttributes_Release(attributes);
	CHECK(IMFSourceReader_SetStreamSelection(listener.reader, (DWORD)MF_SOURCE_READER_ALL_STREAMS, FALSE) == S_OK);
	CHECK(IMFSourceReader_SetStreamSelection(listener.reader, (DWORD)MF_SOURCE_READER_FIRST_VIDEO_STREAM, TRUE) == S_OK);
	CHECK(set_type(listener.reader, (DWORD)MF_SOURCE_READER_FIRST_VIDEO_STREAM, &MFMediaType_Video, &MFVideoFormat_NV12) == S_OK);
	CHECK(IMFSourceReader_ReadSample(listener.reader, (DWORD)MF_SOURCE_READER_FIRST_VIDEO_STREAM, 0, NULL, &flags, NULL, NULL) == E_INVALIDARG);
	CHECK(IMFSourceReader_ReadSample(listener.reader, (DWORD)MF_SOURCE_READER_FIRST_VIDEO_STREAM, 0, NULL, NULL, NULL, NULL) == S_OK);
	CHECK(WaitForSingleObject(listener.done, 20000) == WAIT_OBJECT_0 && listener.status == S_OK);
	CHECK(listener.pictures == PICTURES && listener.ends == 1);
	CHECK(IMFSourceReader_Flush(listener.reader, (DWORD)MF_SOURCE_READER_ALL_STREAMS) == S_OK);
	CHECK(WaitForSingleObject(listener.done, 20000) == WAIT_OBJECT_0 && listener.flushes == 1);
	IMFSourceReader_Release(listener.reader);
	CloseHandle(listener.done);
	return 0;
}

int raven_entry(void)
{
	const WCHAR *line = GetCommandLineW(), *path = line;
	int failed;
	for (; *line; ++line)
		if (*line == L' ')
			path = line + 1;
	CHECK(SUCCEEDED(CoInitializeEx(NULL, COINIT_MULTITHREADED)) && MFStartup(MF_VERSION, MFSTARTUP_FULL) == S_OK);
	if ((failed = check_reading(path)) || (failed = check_callback(path)))
		return failed;
	CHECK(MFShutdown() == S_OK);
	return 0;
}
