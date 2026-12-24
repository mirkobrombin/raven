/* Films of ten pictures and a second of sound, made by the sink writer and read again with the source reader: an AVI file the writer opens
 * itself, and an MP4 file over a byte stream of the program, whose end is told through a callback. The last word of the command line is
 * the path of the files without their ending. The exit code is the line of the first check that failed. */
#define INITGUID
#define COBJMACROS
#include <windows.h>
#include <mfapi.h>
#include <mferror.h>
#include <mfidl.h>
#include <mfreadwrite.h>

#define CHECK(condition) do { if (!(condition)) return __LINE__; } while (0)

enum { WIDTH = 64, HEIGHT = 48, PICTURE = WIDTH * HEIGHT * 4, TENTH = 1000000, RATE = 48000, SOUND = RATE / 10 * 2 };

static HANDLE told;
static HRESULT told_status = E_FAIL;
static void *told_marker;

static HRESULT WINAPI query(IMFSinkWriterCallback *self, REFIID iid, void **out)
{
	*out = IsEqualGUID(iid, &IID_IUnknown) || IsEqualGUID(iid, &IID_IMFSinkWriterCallback) ? self : NULL;
	return *out ? S_OK : E_NOINTERFACE;
}

static ULONG WINAPI reference(IMFSinkWriterCallback *self) { return 2; }
static ULONG WINAPI release(IMFSinkWriterCallback *self) { return 1; }

static HRESULT WINAPI on_finalize(IMFSinkWriterCallback *self, HRESULT status)
{
	told_status = status;
	SetEvent(told);
	return S_OK;
}

static HRESULT WINAPI on_marker(IMFSinkWriterCallback *self, DWORD index, void *context)
{
	told_marker = context;
	return S_OK;
}

static IMFSinkWriterCallbackVtbl table = {query, reference, release, on_finalize, on_marker};
static IMFSinkWriterCallback callback = {&table};

static IMFMediaType *video_type(const GUID *subtype)
{
	IMFMediaType *type;
	if (MFCreateMediaType(&type) != S_OK)
		return NULL;
	IMFMediaType_SetGUID(type, &MF_MT_MAJOR_TYPE, &MFMediaType_Video);
	IMFMediaType_SetGUID(type, &MF_MT_SUBTYPE, subtype);
	IMFMediaType_SetUINT64(type, &MF_MT_FRAME_SIZE, (UINT64)WIDTH << 32 | HEIGHT);
	IMFMediaType_SetUINT64(type, &MF_MT_FRAME_RATE, (UINT64)10 << 32 | 1);
	IMFMediaType_SetUINT32(type, &MF_MT_AVG_BITRATE, 800000);
	return type;
}

static IMFMediaType *audio_type(const GUID *subtype)
{
	IMFMediaType *type;
	if (MFCreateMediaType(&type) != S_OK)
		return NULL;
	IMFMediaType_SetGUID(type, &MF_MT_MAJOR_TYPE, &MFMediaType_Audio);
	IMFMediaType_SetGUID(type, &MF_MT_SUBTYPE, subtype);
	IMFMediaType_SetUINT32(type, &MF_MT_AUDIO_SAMPLES_PER_SECOND, RATE);
	IMFMediaType_SetUINT32(type, &MF_MT_AUDIO_NUM_CHANNELS, 1);
	IMFMediaType_SetUINT32(type, &MF_MT_AUDIO_BITS_PER_SAMPLE, 16);
	return type;
}

/* A picture whose upper half is white: the first lines in memory are its last. */
static void draw(BYTE *bytes)
{
	int at;
	for (at = 0; at < PICTURE; ++at)
		bytes[at] = at < PICTURE / 2 ? 0 : 255;
}

static int write_sample(IMFSinkWriter *writer, DWORD index, DWORD size, int tenth)
{
	IMFSample *sample;
	IMFMediaBuffer *buffer;
	BYTE *bytes;
	CHECK(MFCreateSample(&sample) == S_OK && MFCreateMemoryBuffer(size, &buffer) == S_OK && IMFMediaBuffer_Lock(buffer, &bytes, NULL, NULL) == S_OK);
	if (size == PICTURE)
		draw(bytes);
	else
		ZeroMemory(bytes, size);
	IMFMediaBuffer_Unlock(buffer);
	IMFMediaBuffer_SetCurrentLength(buffer, size);
	IMFSample_AddBuffer(sample, buffer);
	IMFSample_SetSampleTime(sample, (LONGLONG)tenth * TENTH);
	IMFSample_SetSampleDuration(sample, TENTH);
	CHECK(IMFSinkWriter_WriteSample(writer, index, sample) == S_OK);
	IMFMediaBuffer_Release(buffer);
	IMFSample_Release(sample);
	return 0;
}
