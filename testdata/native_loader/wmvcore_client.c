/* A Windows Media film of one second, 64x48 at 10 pictures a second with sound, whose path is the last word of the command line, read through
 * wmvcore.dll: sample by sample, and played against the clocks. The exit code is the line of the first check that failed. */
#define INITGUID
#define COBJMACROS
#include <windows.h>
#include <ole2.h>
#include <strmif.h>
#include <amvideo.h>
#include <uuids.h>
#include <nserror.h>
#include <wmsdkidl.h>
#include <wmsbuffer.h>

#define CHECK(condition) do { if (!(condition)) return __LINE__; } while (0)

enum { TENTH = 1000000, SECOND = 10000000, BYTES = 64 * 48 * 3 };

static HRESULT (WINAPI *create_reader)(IUnknown *, DWORD, IWMReader **);
static HRESULT (WINAPI *create_sync_reader)(IUnknown *, DWORD, IWMSyncReader **);
static HRESULT (WINAPI *create_editor)(IWMMetadataEditor **);
static HRESULT (WINAPI *create_manager)(IWMProfileManager **);
static HRESULT (WINAPI *is_protected)(const WCHAR *, WINBOOL *);
static HRESULT (WINAPI *check_extension)(const WCHAR *);

static int load(void)
{
	const HMODULE library = LoadLibraryW(L"wmvcore.dll");
	CHECK(library);
	CHECK((create_reader = (void *)GetProcAddress(library, "WMCreateReader")));
	CHECK((create_sync_reader = (void *)GetProcAddress(library, "WMCreateSyncReader")));
	CHECK((create_editor = (void *)GetProcAddress(library, "WMCreateEditor")));
	CHECK((create_manager = (void *)GetProcAddress(library, "WMCreateProfileManager")));
	CHECK((is_protected = (void *)GetProcAddress(library, "WMIsContentProtected")));
	CHECK((check_extension = (void *)GetProcAddress(library, "WMCheckURLExtension")));
	return 0;
}

/* White is on the left and blue on the right of the upper lines, which come last. */
static BOOL looks_right(const BYTE *bytes)
{
	const BYTE *const top = bytes + 47 * 64 * 3;
	return top[9] > 0x90 && top[11] > 0x90 && top[61 * 3] > 0x60 && top[61 * 3 + 2] < 0x60;
}

/* ---- sample by sample ---- */

static BYTE room[512];

static int look_at_outputs(IWMSyncReader *reader, DWORD *picture)
{
	WM_MEDIA_TYPE *const type = (WM_MEDIA_TYPE *)room;
	IWMOutputMediaProps *output;
	DWORD count, size, index;
	GUID kind;
	CHECK(IWMSyncReader_GetOutputCount(reader, &count) == S_OK && count == 2);
	CHECK(IWMSyncReader_GetOutputProps(reader, 2, &output) == E_INVALIDARG);
	CHECK(IWMSyncReader_GetOutputProps(reader, 0, &output) == S_OK && IWMOutputMediaProps_GetType(output, &kind) == S_OK);
	*picture = !IsEqualGUID(&kind, &MEDIATYPE_Video);
	IWMOutputMediaProps_Release(output);
	CHECK(IWMSyncReader_GetOutputProps(reader, *picture, &output) == S_OK);
	CHECK(IWMOutputMediaProps_GetMediaType(output, NULL, &size) == S_OK && size == sizeof *type + sizeof(VIDEOINFOHEADER));
	CHECK(IWMOutputMediaProps_GetMediaType(output, type, &size) == S_OK && IsEqualGUID(&type->subtype, &MEDIASUBTYPE_RGB24));
	CHECK(((const VIDEOINFOHEADER *)type->pbFormat)->bmiHeader.biWidth == 64 && ((const VIDEOINFOHEADER *)type->pbFormat)->bmiHeader.biHeight == 48);
	IWMOutputMediaProps_Release(output);
	CHECK(IWMSyncReader_GetOutputFormatCount(reader, *picture, &count) == S_OK && count >= 4);
	for (index = 0; index < count; ++index) {
		CHECK(IWMSyncReader_GetOutputFormat(reader, *picture, index, &output) == S_OK);
		CHECK(IWMSyncReader_SetOutputProps(reader, *picture, output) == S_OK);
		size = sizeof room;
		CHECK(IWMOutputMediaProps_GetMediaType(output, type, &size) == S_OK);
		IWMOutputMediaProps_Release(output);
		if (IsEqualGUID(&type->subtype, &MEDIASUBTYPE_RGB24))
			break;
	}
	CHECK(index < count && IWMSyncReader_GetMaxOutputSampleSize(reader, *picture, &size) == S_OK && size == BYTES);
	CHECK(IWMSyncReader_GetOutputFormat(reader, *picture, count, &output) == NS_E_INVALID_OUTPUT_FORMAT);
	CHECK(IWMSyncReader_GetOutputProps(reader, !*picture, &output) == S_OK);
	size = sizeof room;
	CHECK(IWMOutputMediaProps_GetMediaType(output, type, &size) == S_OK && IsEqualGUID(&type->subtype, &MEDIASUBTYPE_PCM));
	CHECK(((const WAVEFORMATEX *)type->pbFormat)->nSamplesPerSec == 44100 && ((const WAVEFORMATEX *)type->pbFormat)->nChannels == 1);
	IWMOutputMediaProps_Release(output);
	return 0;
}
