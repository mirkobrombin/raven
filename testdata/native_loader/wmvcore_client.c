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

/* Everything that comes, in the order of its times. */
static int read_all(IWMSyncReader *reader, DWORD picture, DWORD *pictures, DWORD *sound, QWORD *first)
{
	QWORD last = 0, time, duration;
	HRESULT status;
	INSSBuffer *buffer;
	DWORD flags, output, length;
	WORD number;
	BYTE *bytes;
	*pictures = *sound = 0;
	*first = ~(QWORD)0;
	while ((status = IWMSyncReader_GetNextSample(reader, 0, &buffer, &time, &duration, &flags, &output, &number)) == S_OK) {
		CHECK(output < 2 && number && time >= last);
		CHECK(INSSBuffer_GetBufferAndLength(buffer, &bytes, &length) == S_OK && length);
		last = time;
		*first = min(*first, time);
		if (output == picture) {
			CHECK(length == BYTES);
			CHECK(looks_right(bytes));
			++*pictures;
		} else
			*sound += length;
		CHECK(INSSBuffer_Release(buffer) == 0);
	}
	CHECK(status == NS_E_NO_MORE_SAMPLES);
	return 0;
}

static int look_at_header(IWMSyncReader *reader)
{
	IWMHeaderInfo3 *info;
	IWMProfile3 *profile;
	IWMStreamConfig *stream;
	WMT_ATTR_DATATYPE type;
	QWORD duration = 0;
	WINBOOL truth = FALSE;
	WCHAR name[64];
	WORD size = sizeof duration, any = 0, count, length;
	DWORD streams;
	GUID kind;
	CHECK(IWMSyncReader_QueryInterface(reader, &IID_IWMHeaderInfo3, (void **)&info) == S_OK);
	CHECK(IWMHeaderInfo3_GetAttributeByName(info, &any, L"Duration", &type, (BYTE *)&duration, &size) == S_OK);
	CHECK(type == WMT_TYPE_QWORD && size == sizeof duration);
	if (duration <= SECOND * 8 / 10 || duration >= SECOND * 13 / 10)
		return 10000 + (int)(duration / (SECOND / 1000));
	size = sizeof truth;
	CHECK(IWMHeaderInfo3_GetAttributeByName(info, &any, L"HasVideo", &type, (BYTE *)&truth, &size) == S_OK && type == WMT_TYPE_BOOL && truth);
	CHECK(IWMHeaderInfo3_GetAttributeByName(info, &any, L"NoSuchThing", &type, NULL, &size) == (HRESULT)0xc00d07f0);
	CHECK(IWMHeaderInfo3_GetAttributeCount(info, 0, &count) == S_OK && count >= 10);
	length = ARRAYSIZE(name);
	size = 0;
	CHECK(IWMHeaderInfo3_GetAttributeByIndex(info, count - 1, &any, name, &length, &type, NULL, &size) == S_OK && length == lstrlenW(name) + 1);
	CHECK(IWMHeaderInfo3_SetAttribute(info, 0, L"Title", WMT_TYPE_STRING, (const BYTE *)L"a", 4) == NS_E_ATTRIBUTE_READ_ONLY);
	IWMHeaderInfo3_Release(info);
	CHECK(IWMSyncReader_QueryInterface(reader, &IID_IWMProfile3, (void **)&profile) == S_OK);
	CHECK(IWMProfile3_GetStreamCount(profile, &streams) == S_OK && streams == 2);
	CHECK(IWMProfile3_GetStream(profile, 0, &stream) == S_OK && IWMStreamConfig_GetStreamType(stream, &kind) == S_OK);
	CHECK(IsEqualGUID(&kind, &MEDIATYPE_Video) || IsEqualGUID(&kind, &MEDIATYPE_Audio));
	IWMStreamConfig_Release(stream);
	CHECK(IWMProfile3_GetStream(profile, 2, &stream) == E_INVALIDARG);
	IWMProfile3_Release(profile);
	return 0;
}

static int read_samples(const WCHAR *path)
{
	WMT_STREAM_SELECTION selection = WMT_OFF;
	IWMSyncReader *reader;
	DWORD picture, pictures, sound, flags, length;
	QWORD first, time, duration;
	INSSBuffer *buffer;
	WCHAR self[MAX_PATH];
	WORD sound_number, picture_number;
	int line;
	CHECK(create_sync_reader(NULL, 0, &reader) == S_OK);
	CHECK(IWMSyncReader_Close(reader) == NS_E_INVALID_REQUEST);
	GetModuleFileNameW(NULL, self, ARRAYSIZE(self));
	CHECK(IWMSyncReader_Open(reader, self) == NS_E_INVALID_INPUT_FORMAT && IWMSyncReader_Open(reader, L"C:\\no-such-film.wmv") == NS_E_FILE_NOT_FOUND);
	CHECK(IWMSyncReader_Open(reader, path) == S_OK && IWMSyncReader_Open(reader, path) == NS_E_INVALID_REQUEST);
	if ((line = look_at_header(reader)) || (line = look_at_outputs(reader, &picture)) || (line = read_all(reader, picture, &pictures, &sound, &first)))
		return line;
	CHECK(pictures == 10 && sound > 44100 * 2 * 8 / 10 && sound < 44100 * 2 * 13 / 10 && first < TENTH);
	CHECK(IWMSyncReader_GetStreamNumberForOutput(reader, !picture, &sound_number) == S_OK);
	CHECK(IWMSyncReader_GetStreamNumberForOutput(reader, picture, &picture_number) == S_OK && picture_number != sound_number);
	CHECK(IWMSyncReader_SetStreamsSelected(reader, 1, &sound_number, &selection) == S_OK && IWMSyncReader_SetRange(reader, 0, 5 * TENTH) == S_OK);
	if ((line = read_all(reader, picture, &pictures, &sound, &first)))
		return line;
	CHECK(pictures >= 4 && pictures <= 6 && !sound);
	/* As the file has them they are far smaller, and only the first one stands alone. */
	CHECK(IWMSyncReader_SetReadStreamSamples(reader, picture_number, TRUE) == S_OK && IWMSyncReader_SetRange(reader, 0, 0) == S_OK);
	CHECK(IWMSyncReader_GetNextSample(reader, picture_number, &buffer, &time, &duration, &flags, NULL, NULL) == S_OK);
	CHECK(INSSBuffer_GetLength(buffer, &length) == S_OK && length && length < BYTES && (flags & WM_SF_CLEANPOINT));
	INSSBuffer_Release(buffer);
	CHECK(IWMSyncReader_Close(reader) == S_OK && IWMSyncReader_Release(reader) == 0);
	return 0;
}

/* ---- played ---- */

typedef struct {
	IWMReaderCallback face;
	IWMReaderCallbackAdvanced more;
	HANDLE opened, stopped, ended, closed, told;
	DWORD picture;
	LONG started, pictures, sound, wrong, own;
	QWORD last, told_time;
	DWORD first_tick, last_tick;
} listener;

static listener *of_more(IWMReaderCallbackAdvanced *face) { return CONTAINING_RECORD(face, listener, more); }

static HRESULT WINAPI heard_query(IWMReaderCallback *face, REFIID iid, void **out)
{
	*out = IsEqualGUID(iid, &IID_IUnknown) || IsEqualGUID(iid, &IID_IWMReaderCallback) ? (void *)face :
		IsEqualGUID(iid, &IID_IWMReaderCallbackAdvanced) ? (void *)&((listener *)face)->more : NULL;
	return *out ? S_OK : E_NOINTERFACE;
}
static ULONG WINAPI heard_reference(IWMReaderCallback *face) { return (void)face, 2; }
static HRESULT WINAPI heard_status(IWMReaderCallback *face, WMT_STATUS status, HRESULT result, WMT_ATTR_DATATYPE type, BYTE *value, void *context)
{
	listener *const self = (listener *)face;
	(void)type;
	self->wrong += FAILED(result) || !value || context != self;
	if (status == WMT_OPENED)
		SetEvent(self->opened);
	else if (status == WMT_STARTED)
		++self->started;
	else if (status == WMT_STOPPED)
		SetEvent(self->stopped);
	else if (status == WMT_EOF)
		SetEvent(self->ended);
	else if (status == WMT_CLOSED)
		SetEvent(self->closed);
	return S_OK;
}
static HRESULT WINAPI heard_sample(IWMReaderCallback *face, DWORD output, QWORD time, QWORD duration, DWORD flags, INSSBuffer *sample, void *context)
{
	listener *const self = (listener *)face;
	DWORD length;
	BYTE *bytes;
	(void)duration, (void)flags;
	self->wrong += context != self || time < self->last;
	self->last = time;
	INSSBuffer_GetBufferAndLength(sample, &bytes, &length);
	if (output != self->picture) {
		self->sound += length;
		return S_OK;
	}
	self->wrong += length != BYTES || !looks_right(bytes);
	self->last_tick = GetTickCount();
	if (!self->pictures++)
		self->first_tick = self->last_tick;
	return S_OK;
}
static IWMReaderCallbackVtbl heard_table = {heard_query, heard_reference, heard_reference, heard_status, heard_sample};

static HRESULT WINAPI more_query(IWMReaderCallbackAdvanced *face, REFIID iid, void **out) { return heard_query(&of_more(face)->face, iid, out); }
static ULONG WINAPI more_reference(IWMReaderCallbackAdvanced *face) { return (void)face, 2; }
static HRESULT WINAPI more_sample(IWMReaderCallbackAdvanced *face, WORD number, QWORD time, QWORD duration, DWORD flags, INSSBuffer *sample, void *context)
{
	(void)number, (void)time, (void)duration, (void)flags, (void)sample, (void)context;
	++of_more(face)->wrong;
	return S_OK;
}
static HRESULT WINAPI more_time(IWMReaderCallbackAdvanced *face, QWORD time, void *context)
{
	(void)context;
	of_more(face)->told_time = time;
	SetEvent(of_more(face)->told);
	return S_OK;
}
static HRESULT WINAPI more_selection(IWMReaderCallbackAdvanced *face, WORD count, WORD *numbers, WMT_STREAM_SELECTION *selections, void *context)
{
	(void)face, (void)count, (void)numbers, (void)selections, (void)context;
	return S_OK;
}
static HRESULT WINAPI more_changed(IWMReaderCallbackAdvanced *face, DWORD output, WM_MEDIA_TYPE *type, void *context)
{
	(void)face, (void)output, (void)type, (void)context;
	return S_OK;
}
static HRESULT WINAPI more_stream_buffer(IWMReaderCallbackAdvanced *face, WORD number, DWORD size, INSSBuffer **out, void *context)
{
	(void)face, (void)number, (void)size, (void)out, (void)context;
	return E_NOTIMPL;
}
/* Refusing the first buffer loses its sample and nothing else. */
static HRESULT WINAPI more_buffer(IWMReaderCallbackAdvanced *face, DWORD output, DWORD size, INSSBuffer **out, void *context)
{
	(void)output, (void)size, (void)out, (void)context;
	++of_more(face)->own;
	return E_OUTOFMEMORY;
}
static IWMReaderCallbackAdvancedVtbl more_table = {more_query, more_reference, more_reference, more_sample, more_time, more_selection, more_changed,
	more_stream_buffer, more_buffer};

static BOOL came(HANDLE event) { return WaitForSingleObject(event, 20000) == WAIT_OBJECT_0; }

static int play(const WCHAR *path)
{
	static listener self;
	IWMReaderAdvanced2 *advanced;
	IWMOutputMediaProps *output;
	IWMReader *reader;
	DWORD count;
	GUID kind;
	self.face.lpVtbl = &heard_table;
	self.more.lpVtbl = &more_table;
	self.opened = CreateEventW(NULL, FALSE, FALSE, NULL);
	self.stopped = CreateEventW(NULL, FALSE, FALSE, NULL);
	self.ended = CreateEventW(NULL, FALSE, FALSE, NULL);
	self.closed = CreateEventW(NULL, FALSE, FALSE, NULL);
	self.told = CreateEventW(NULL, FALSE, FALSE, NULL);
	CHECK(create_reader(NULL, 0, &reader) == S_OK && IWMReader_Start(reader, 0, 0, 1, NULL) == NS_E_INVALID_REQUEST);
	CHECK(IWMReader_Open(reader, path, &self.face, &self) == S_OK && came(self.opened));
	CHECK(IWMReader_GetOutputCount(reader, &count) == S_OK && count == 2 && IWMReader_GetOutputProps(reader, 0, &output) == S_OK);
	CHECK(IWMOutputMediaProps_GetType(output, &kind) == S_OK);
	IWMOutputMediaProps_Release(output);
	self.picture = !IsEqualGUID(&kind, &MEDIATYPE_Video);
	/* In real time: nine tenths of a second lie between the first picture and the last. */
	CHECK(IWMReader_Start(reader, 0, 0, 1, &self) == S_OK && came(self.ended));
	CHECK(self.started == 1 && self.pictures == 10 && self.sound > 44100 && !self.wrong);
	CHECK(self.last_tick - self.first_tick > 500);
	CHECK(IWMReader_Stop(reader) == S_OK && came(self.stopped));
	/* By the program's own clock: what lies before the time it tells comes at once, and nothing after it. */
	CHECK(IWMReader_QueryInterface(reader, &IID_IWMReaderAdvanced2, (void **)&advanced) == S_OK);
	CHECK(IWMReaderAdvanced2_DeliverTime(advanced, 0) == E_UNEXPECTED && IWMReaderAdvanced2_SetUserProvidedClock(advanced, TRUE) == S_OK);
	self.pictures = self.sound = 0;
	self.last = 0;
	CHECK(IWMReader_Start(reader, 0, 0, 1, &self) == S_OK && IWMReaderAdvanced2_DeliverTime(advanced, 0) == S_OK);
	while (self.started != 2)
		Sleep(1);
	CHECK(IWMReaderAdvanced2_DeliverTime(advanced, 45 * TENTH / 10) == S_OK);
	do
		CHECK(came(self.told));
	while (self.told_time != 45 * TENTH / 10);
	CHECK(self.pictures >= 4 && self.pictures <= 6 && self.last <= 45 * TENTH / 10 && !self.wrong);
	/* With buffers of the program's own, none of which it gives. */
	CHECK(IWMReaderAdvanced2_SetAllocateForOutput(advanced, self.picture, TRUE) == S_OK);
	count = self.pictures;
	CHECK(IWMReaderAdvanced2_DeliverTime(advanced, 20 * TENTH) == S_OK && came(self.ended));
	CHECK((DWORD)self.pictures == count && self.own == 10 - (LONG)count && !self.wrong);
	IWMReaderAdvanced2_Release(advanced);
	CHECK(IWMReader_Close(reader) == S_OK && came(self.closed) && IWMReader_Release(reader) == 0);
	return 0;
}

/* ---- the rest ---- */

static int look_around(const WCHAR *path)
{
	IWMProfileManager *manager;
	IWMMetadataEditor *editor;
	IWMStreamConfig *stream;
	IWMHeaderInfo *info;
	IWMProfile *profile;
	WINBOOL truth = TRUE;
	DWORD count;
	WORD markers;
	CHECK(is_protected(path, &truth) == S_FALSE && !truth);
	CHECK(check_extension(L"http://localhost/a.WMV") == S_OK && check_extension(L"a.ogg") == NS_E_INVALID_NAME);
	CHECK(create_editor(&editor) == S_OK && IWMMetadataEditor_Open(editor, path) == S_OK);
	CHECK(IWMMetadataEditor_QueryInterface(editor, &IID_IWMHeaderInfo, (void **)&info) == S_OK && IWMHeaderInfo_GetMarkerCount(info, &markers) == S_OK);
	IWMHeaderInfo_Release(info);
	CHECK(IWMMetadataEditor_Close(editor) == S_OK && IWMMetadataEditor_Release(editor) == 0);
	CHECK(create_manager(&manager) == S_OK && IWMProfileManager_CreateEmptyProfile(manager, WMT_VER_9_0, &profile) == S_OK);
	CHECK(IWMProfile_CreateNewStream(profile, &MEDIATYPE_Audio, &stream) == S_OK && IWMStreamConfig_SetStreamNumber(stream, 3) == S_OK);
	CHECK(IWMProfile_AddStream(profile, stream) == S_OK && IWMProfile_AddStream(profile, stream) == NS_E_INVALID_STREAM);
	IWMStreamConfig_Release(stream);
	CHECK(IWMProfile_GetStreamByNumber(profile, 3, &stream) == S_OK && IWMProfile_RemoveStream(profile, stream) == S_OK);
	IWMStreamConfig_Release(stream);
	CHECK(IWMProfile_GetStreamCount(profile, &count) == S_OK && !count && IWMProfile_Release(profile) == 0 && IWMProfileManager_Release(manager) == 0);
	return 0;
}

static const WCHAR *last_word(void)
{
	const WCHAR *const line = GetCommandLineW();
	const WCHAR *at = line + lstrlenW(line);
	while (at > line && at[-1] != L' ')
		--at;
	return at;
}

int raven_entry(void)
{
	const WCHAR *const path = last_word();
	int line;
	CHECK(SUCCEEDED(CoInitializeEx(NULL, COINIT_MULTITHREADED)));
	if ((line = load()) || (line = read_samples(path)) || (line = play(path)))
		return line;
	return look_around(path);
}
