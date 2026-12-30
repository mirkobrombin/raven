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
#include <cguid.h>
#include <mfapi.h>
#include <mferror.h>
#include <mfidl.h>
#include <mftransform.h>
#include <icodecapi.h>

#define CHECK(condition) do { if (!(condition)) return __LINE__; } while (0)

DEFINE_GUID(gop_size, 0x95f31b26, 0x95a4, 0x41aa, 0x93, 0x03, 0x24, 0x6a, 0x7f, 0xc6, 0xee, 0xf1);
DEFINE_GUID(rate_control, 0x1c0608e9, 0x370c, 0x4710, 0x8a, 0x58, 0xcb, 0x61, 0x81, 0xc4, 0x24, 0x23);
DEFINE_GUID(quality, 0xfcbf57a3, 0x7ea5, 0x4b0c, 0x96, 0x44, 0x69, 0xb4, 0x0c, 0x39, 0xc3, 0x91);

enum { WIDTH = 64, HEIGHT = 48, PICTURE = WIDTH * HEIGHT * 3 / 2, COUNT = 12, LENGTH = 400000 };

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
	CHECK(MFCreateMemoryBuffer(PICTURE, &buffer) == S_OK && IMFMediaBuffer_Lock(buffer, &bytes, NULL, NULL) == S_OK);
	for (UINT32 at = 0; at < PICTURE; ++at)
		bytes[at] = at < WIDTH * HEIGHT ? 16 + (at % WIDTH + index * 8) % 200 : 128;
	CHECK(IMFMediaBuffer_Unlock(buffer) == S_OK && IMFMediaBuffer_SetCurrentLength(buffer, PICTURE) == S_OK);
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

static int find_encoder(void)
{
	const MFT_REGISTER_TYPE_INFO input = {MFMediaType_Video, MFVideoFormat_NV12}, output = {MFMediaType_Video, MFVideoFormat_H264};
	IMFActivate **list = NULL;
	UINT32 count = 0;
	CHECK(MFTEnumEx(MFT_CATEGORY_VIDEO_ENCODER, MFT_ENUM_FLAG_SYNCMFT | MFT_ENUM_FLAG_SORTANDFILTER, &input, &output, &list, &count) == S_OK && count);
	CHECK(IMFActivate_ActivateObject(list[0], &IID_IMFTransform, (void **)&transform) == S_OK);
	while (count)
		IMFActivate_Release(list[--count]);
	CoTaskMemFree(list);
	return 0;
}

static int set_types(void)
{
	IMFMediaType *output, *input, *second;
	UINT64 both;
	GUID subtype;
	CHECK(IMFTransform_GetOutputAvailableType(transform, 0, 0, &output) == S_OK);
	CHECK(IMFTransform_GetOutputAvailableType(transform, 0, 1, &second) == MF_E_NO_MORE_TYPES);
	CHECK(IMFMediaType_GetGUID(output, &MF_MT_SUBTYPE, &subtype) == S_OK && IsEqualGUID(&subtype, &MFVideoFormat_H264));
	CHECK(IMFTransform_GetInputAvailableType(transform, 0, 0, &input) == MF_E_TRANSFORM_TYPE_NOT_SET);
	/* Without a size, a rate and a bitrate it is no type yet. */
	CHECK(IMFTransform_SetOutputType(transform, 0, output, 0) == MF_E_INVALIDMEDIATYPE);
	CHECK(IMFMediaType_SetUINT64(output, &MF_MT_FRAME_SIZE, (UINT64)WIDTH << 32 | HEIGHT) == S_OK);
	CHECK(IMFMediaType_SetUINT64(output, &MF_MT_FRAME_RATE, (UINT64)25 << 32 | 1) == S_OK);
	CHECK(IMFMediaType_SetUINT32(output, &MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive) == S_OK);
	CHECK(IMFTransform_SetOutputType(transform, 0, output, 0) == MF_E_INVALIDMEDIATYPE);
	CHECK(IMFMediaType_SetUINT32(output, &MF_MT_AVG_BITRATE, 500000) == S_OK);
	CHECK(IMFTransform_SetOutputType(transform, 0, output, MFT_SET_TYPE_TEST_ONLY) == S_OK);
	CHECK(IMFTransform_GetOutputCurrentType(transform, 0, &second) == MF_E_TRANSFORM_TYPE_NOT_SET);
	CHECK(IMFTransform_SetOutputType(transform, 0, output, 0) == S_OK);
	IMFMediaType_Release(output);

	CHECK(IMFTransform_GetInputAvailableType(transform, 0, 2, &input) == S_OK);
	CHECK(IMFMediaType_GetGUID(input, &MF_MT_SUBTYPE, &subtype) == S_OK && IsEqualGUID(&subtype, &MFVideoFormat_NV12));
	CHECK(IMFMediaType_GetUINT64(input, &MF_MT_FRAME_SIZE, &both) == S_OK && both == ((UINT64)WIDTH << 32 | HEIGHT));
	CHECK(IMFMediaType_SetUINT64(input, &MF_MT_FRAME_SIZE, (UINT64)WIDTH << 32 | 32) == S_OK);
	CHECK(IMFTransform_SetInputType(transform, 0, input, 0) == MF_E_INVALIDMEDIATYPE);
	CHECK(IMFMediaType_SetUINT64(input, &MF_MT_FRAME_SIZE, both) == S_OK && IMFTransform_SetInputType(transform, 0, input, 0) == S_OK);
	IMFMediaType_Release(input);
	return 0;
}

static int check_header(void)
{
	IMFMediaType *type;
	UINT32 size = 0;
	BYTE *bytes;
	CHECK(IMFTransform_GetOutputCurrentType(transform, 0, &type) == S_OK);
	CHECK(IMFMediaType_GetAllocatedBlob(type, &MF_MT_MPEG_SEQUENCE_HEADER, &bytes, &size) == S_OK && size > 8);
	CHECK(starts_with(bytes, size, 7) && !bytes[2] && bytes[5] == 77);
	CoTaskMemFree(bytes);
	IMFMediaType_Release(type);
	return 0;
}

static int check_settings(void)
{
	ICodecAPI *codec;
	VARIANT value = {0}, least, most, step;
	CHECK(IMFTransform_QueryInterface(transform, &IID_ICodecAPI, (void **)&codec) == S_OK);
	CHECK(ICodecAPI_IsSupported(codec, &gop_size) == S_OK && ICodecAPI_IsSupported(codec, &GUID_NULL) != S_OK);
	CHECK(ICodecAPI_GetParameterRange(codec, &quality, &least, &most, &step) == S_OK && V_UI4(&least) == 0 && V_UI4(&most) == 100);
	V_VT(&value) = VT_UI4;
	V_UI4(&value) = 101;
	CHECK(ICodecAPI_SetValue(codec, &quality, &value) == E_INVALIDARG);
	V_UI4(&value) = 90;
	CHECK(ICodecAPI_SetValue(codec, &quality, &value) == S_OK);
	V_UI4(&value) = 3;
	CHECK(ICodecAPI_SetValue(codec, &rate_control, &value) == S_OK);
	V_UI4(&value) = 4;
	CHECK(ICodecAPI_SetValue(codec, &gop_size, &value) == S_OK);
	V_UI4(&value) = 0;
	CHECK(ICodecAPI_GetValue(codec, &gop_size, &value) == S_OK && V_VT(&value) == VT_UI4 && V_UI4(&value) == 4);
	ICodecAPI_Release(codec);
	return 0;
}

int raven_entry(void)
{
	MFT_OUTPUT_STREAM_INFO info;
	DWORD flags = 0;
	int failed;
	CHECK(SUCCEEDED(CoInitializeEx(NULL, COINIT_MULTITHREADED)) && MFStartup(MF_VERSION, MFSTARTUP_FULL) == S_OK);
	if ((failed = find_encoder()) || (failed = set_types()) || (failed = check_header()))
		return failed;
	CHECK(IMFTransform_GetOutputStreamInfo(transform, 0, &info) == S_OK && info.cbSize >= PICTURE && !(info.dwFlags & MFT_OUTPUT_STREAM_PROVIDES_SAMPLES));
	CHECK(MFCreateSample(&out) == S_OK && MFCreateMemoryBuffer(info.cbSize, &room) == S_OK && IMFSample_AddBuffer(out, room) == S_OK);
	CHECK(IMFTransform_GetInputStatus(transform, 0, &flags) == S_OK && flags == MFT_INPUT_STATUS_ACCEPT_DATA);
	CHECK(IMFTransform_GetOutputStatus(transform, &flags) == S_OK && !flags);
	CHECK(IMFTransform_ProcessMessage(transform, MFT_MESSAGE_NOTIFY_BEGIN_STREAMING, 0) == S_OK);
	if ((failed = encode()))
		return failed;
	CHECK(keys >= 1 && with_sets == keys);
	/* After all of it came out another stream may begin, here with a whole picture at least every four. */
	if ((failed = check_settings()) || (failed = encode()))
		return failed;
	CHECK(keys >= 3 && with_sets == keys);
	/* Pictures that are thrown away leave nothing behind. */
	CHECK(!put(0) && IMFTransform_ProcessMessage(transform, MFT_MESSAGE_COMMAND_FLUSH, 0) == S_OK);
	CHECK(IMFTransform_GetOutputStatus(transform, &flags) == S_OK && !flags);
	IMFSample_Release(out);
	IMFMediaBuffer_Release(room);
	CHECK(!IMFTransform_Release(transform) && MFShutdown() == S_OK);
	return 0;
}
