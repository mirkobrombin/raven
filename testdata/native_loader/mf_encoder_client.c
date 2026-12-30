/* The H.264 encoder as a transform: a program finds it by category and types, sets the output type before the input type, and gives it
 * twelve pictures of 64x48. Every one comes out as a sample with start codes and its own time, the first with the parameter sets, which
 * the output type has before any picture. The exit code is the line of the first check that failed. */
#undef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#undef WINVER
#define WINVER 0x0A00
#define INITGUID
#define COBJMACROS
#include <windows.h>
#include <mfapi.h>
#include <mferror.h>
#include <mfidl.h>
#include <mftransform.h>
#include <icodecapi.h>

#define CHECK(condition) do { if (!(condition)) return __LINE__; } while (0)

DEFINE_GUID(gop_size, 0x95f31b26, 0x95a4, 0x41aa, 0x93, 0x03, 0x24, 0x6a, 0x7f, 0xc6, 0xee, 0xf1);
DEFINE_GUID(rate_control, 0x1c0608e9, 0x370c, 0x4710, 0x8a, 0x58, 0xcb, 0x61, 0x81, 0xc4, 0x24, 0x23);
DEFINE_GUID(quality, 0xfcbf57a3, 0x7ea5, 0x4b0c, 0x96, 0x44, 0x69, 0xb4, 0x0c, 0x39, 0xc3, 0x91);

enum { WIDTH = 64, HEIGHT = 48, SIZE = WIDTH * HEIGHT * 3 / 2, COUNT = 12, LENGTH = 400000 };

static IMFTransform *transform;
static IMFSample *out;
static IMFMediaBuffer *room;
/* What came out since the last look. */
static UINT32 came, keys, with_sets;
static LONGLONG expected;

static BOOL starts_with(const BYTE *bytes, DWORD size, unsigned kind)
{
	const DWORD at = size > 4 && !bytes[2] ? 4 : 3;
	return size > at && !bytes[0] && !bytes[1] && bytes[at - 1] == 1 && (bytes[at] & 31) == kind;
}

static int put(UINT32 index)
{
	IMFMediaBuffer *buffer;
	IMFSample *sample;
	BYTE *bytes;
	CHECK(MFCreateMemoryBuffer(SIZE, &buffer) == S_OK && IMFMediaBuffer_Lock(buffer, &bytes, NULL, NULL) == S_OK);
	for (UINT32 at = 0; at < SIZE; ++at)
		bytes[at] = at < WIDTH * HEIGHT ? 16 + (at % WIDTH + index * 8) % 200 : 128;
	CHECK(IMFMediaBuffer_Unlock(buffer) == S_OK && IMFMediaBuffer_SetCurrentLength(buffer, SIZE) == S_OK);
	CHECK(MFCreateSample(&sample) == S_OK && IMFSample_AddBuffer(sample, buffer) == S_OK);
	CHECK(IMFSample_SetSampleTime(sample, (LONGLONG)index * LENGTH) == S_OK && IMFSample_SetSampleDuration(sample, LENGTH) == S_OK);
	CHECK(IMFTransform_ProcessInput(transform, 0, sample, 0) == S_OK);
	IMFSample_Release(sample);
	IMFMediaBuffer_Release(buffer);
	return 0;
}

/* Takes what is there. */
static int take(void)
{
	for (;;) {
		MFT_OUTPUT_DATA_BUFFER data = {0, out, 0, NULL};
		DWORD happened, size;
		UINT32 whole = 0;
		LONGLONG time;
		BYTE *bytes;
		const HRESULT status = IMFTransform_ProcessOutput(transform, 0, 1, &data, &happened);
		if (status == MF_E_TRANSFORM_NEED_MORE_INPUT)
			return 0;
		CHECK(status == S_OK);
		CHECK(IMFSample_GetSampleTime(out, &time) == S_OK && time == expected);
		CHECK(IMFSample_GetSampleDuration(out, &time) == S_OK && time == LENGTH);
		CHECK(IMFSample_GetUINT32(out, &MFSampleExtension_CleanPoint, &whole) == S_OK && (came || whole));
		CHECK(IMFMediaBuffer_Lock(room, &bytes, NULL, &size) == S_OK && size > 4 && !bytes[0] && !bytes[1]);
		with_sets += starts_with(bytes, size, 7);
		CHECK(IMFMediaBuffer_Unlock(room) == S_OK);
		keys += whole;
		++came;
		expected += LENGTH;
	}
}

static int encode(void)
{
	int failed;
	came = keys = with_sets = 0;
	expected = 0;
	for (UINT32 index = 0; index < COUNT; ++index)
		if ((failed = put(index)) || (failed = take()))
			return failed;
	CHECK(IMFTransform_ProcessMessage(transform, MFT_MESSAGE_NOTIFY_END_OF_STREAM, 0) == S_OK);
	CHECK(IMFTransform_ProcessMessage(transform, MFT_MESSAGE_COMMAND_DRAIN, 0) == S_OK);
	if ((failed = take()))
		return failed;
	CHECK(came == COUNT);
	return 0;
}
