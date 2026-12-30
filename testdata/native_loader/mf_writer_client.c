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

static int fill(IMFSinkWriter *writer, const GUID *video, const GUID *audio)
{
	IMFMediaType *kept_video = video_type(video), *kept_audio = audio_type(audio), *given_video = video_type(&MFVideoFormat_RGB32), *given_audio = audio_type(&MFAudioFormat_PCM);
	MF_SINK_WRITER_STATISTICS seen = {sizeof seen};
	DWORD video_index, audio_index;
	int at, failed;
	CHECK(kept_video && kept_audio && given_video && given_audio);
	CHECK(IMFSinkWriter_BeginWriting(writer) == MF_E_INVALIDREQUEST);
	CHECK(IMFSinkWriter_AddStream(writer, kept_video, &video_index) == S_OK && video_index == 0);
	CHECK(IMFSinkWriter_AddStream(writer, kept_audio, &audio_index) == S_OK && audio_index == 1);
	CHECK(IMFSinkWriter_SetInputMediaType(writer, 2, given_video, NULL) == MF_E_INVALIDSTREAMNUMBER);
	CHECK(IMFSinkWriter_SetInputMediaType(writer, 0, given_audio, NULL) == MF_E_INVALIDMEDIATYPE);
	CHECK(IMFSinkWriter_SetInputMediaType(writer, 0, given_video, NULL) == S_OK && IMFSinkWriter_SetInputMediaType(writer, 1, given_audio, NULL) == S_OK);
	CHECK(IMFSinkWriter_BeginWriting(writer) == S_OK && IMFSinkWriter_BeginWriting(writer) == MF_E_INVALIDREQUEST);
	CHECK(IMFSinkWriter_AddStream(writer, kept_video, &audio_index) == MF_E_INVALIDREQUEST);
	for (at = 0; at < 10; ++at)
		if ((failed = write_sample(writer, 0, PICTURE, at)) || (failed = write_sample(writer, 1, SOUND, at)))
			return failed;
	CHECK(IMFSinkWriter_GetStatistics(writer, 0, &seen) == S_OK && seen.qwNumSamplesReceived == 10 && seen.llLastTimestampReceived == 9 * TENTH);
	CHECK(IMFSinkWriter_GetStatistics(writer, (DWORD)MF_SINK_WRITER_ALL_STREAMS, &seen) == S_OK && seen.qwNumSamplesReceived == 20);
	IMFMediaType_Release(kept_video);
	IMFMediaType_Release(kept_audio);
	IMFMediaType_Release(given_video);
	IMFMediaType_Release(given_audio);
	return 0;
}

/* The samples of a stream, and whether each picture has its upper half white. */
static int read_stream(IMFSourceReader *reader, DWORD index, IMFMediaType *type, int *samples, DWORD *total)
{
	DWORD flags = 0;
	*samples = 0;
	*total = 0;
	CHECK(IMFSourceReader_SetCurrentMediaType(reader, index, NULL, type) == S_OK);
	while (!(flags & MF_SOURCE_READERF_ENDOFSTREAM)) {
		IMFSample *sample = NULL;
		IMFMediaBuffer *buffer;
		LONGLONG time;
		BYTE *bytes;
		DWORD size;
		CHECK(IMFSourceReader_ReadSample(reader, index, 0, NULL, &flags, &time, &sample) == S_OK);
		if (!sample)
			continue;
		CHECK(IMFSample_ConvertToContiguousBuffer(sample, &buffer) == S_OK && IMFMediaBuffer_Lock(buffer, &bytes, NULL, &size) == S_OK);
		if (index == (DWORD)MF_SOURCE_READER_FIRST_VIDEO_STREAM)
			CHECK(size == PICTURE && bytes[WIDTH * 4 * 4 + 128] > 200 && bytes[PICTURE - WIDTH * 4 * 4 + 128] < 55 && time / TENTH == *samples);
		*total += size;
		++*samples;
		IMFMediaBuffer_Unlock(buffer);
		IMFMediaBuffer_Release(buffer);
		IMFSample_Release(sample);
	}
	return 0;
}

static int check_file(const WCHAR *path, DWORD least_sound)
{
	IMFMediaType *video = video_type(&MFVideoFormat_RGB32), *audio = audio_type(&MFAudioFormat_PCM);
	IMFSourceReader *reader;
	int samples, failed;
	DWORD total;
	CHECK(MFCreateSourceReaderFromURL(path, NULL, &reader) == S_OK);
	if ((failed = read_stream(reader, (DWORD)MF_SOURCE_READER_FIRST_VIDEO_STREAM, video, &samples, &total)))
		return failed;
	CHECK(samples == 10);
	if ((failed = read_stream(reader, (DWORD)MF_SOURCE_READER_FIRST_AUDIO_STREAM, audio, &samples, &total)))
		return failed;
	CHECK(total >= least_sound);
	IMFSourceReader_Release(reader);
	IMFMediaType_Release(video);
	IMFMediaType_Release(audio);
	return 0;
}

static int check_avi(const WCHAR *path)
{
	IMFSinkWriter *writer;
	int failed;
	CHECK(MFCreateSinkWriterFromURL(path, NULL, NULL, &writer) == S_OK);
	if ((failed = fill(writer, &MFVideoFormat_MJPG, &MFAudioFormat_PCM)))
		return failed;
	CHECK(IMFSinkWriter_PlaceMarker(writer, 0, NULL) == MF_E_INVALIDREQUEST);
	CHECK(IMFSinkWriter_Finalize(writer) == S_OK && IMFSinkWriter_Finalize(writer) == MF_E_INVALIDREQUEST);
	IMFSinkWriter_Release(writer);
	return check_file(path, RATE * 2);
}

static int check_mp4(const WCHAR *path)
{
	IMFAttributes *attributes;
	IMFByteStream *bytes;
	IMFSinkWriter *writer;
	int failed;
	CHECK((told = CreateEventW(NULL, FALSE, FALSE, NULL)) && MFCreateAttributes(&attributes, 2) == S_OK);
	CHECK(MFCreateFile(MF_ACCESSMODE_READWRITE, MF_OPENMODE_DELETE_IF_EXIST, MF_FILEFLAGS_NONE, path, &bytes) == S_OK);
	CHECK(MFCreateSinkWriterFromURL(NULL, bytes, NULL, &writer) == E_INVALIDARG);
	IMFAttributes_SetGUID(attributes, &MF_TRANSCODE_CONTAINERTYPE, &MFTranscodeContainerType_MPEG4);
	IMFAttributes_SetUnknown(attributes, &MF_SINK_WRITER_ASYNC_CALLBACK, (IUnknown *)&callback);
	CHECK(MFCreateSinkWriterFromURL(NULL, bytes, attributes, &writer) == S_OK);
	if ((failed = fill(writer, &MFVideoFormat_MP4V, &MFAudioFormat_AAC)))
		return failed;
	CHECK(IMFSinkWriter_PlaceMarker(writer, 0, &told) == S_OK && told_marker == &told);
	CHECK(IMFSinkWriter_Finalize(writer) == S_OK && WaitForSingleObject(told, 20000) == WAIT_OBJECT_0 && told_status == S_OK);
	IMFSinkWriter_Release(writer);
	IMFAttributes_Release(attributes);
	CHECK(IMFByteStream_Close(bytes) == S_OK);
	IMFByteStream_Release(bytes);
	return check_file(path, RATE * 2 * 9 / 10);
}

/* The encoded sound of a file goes into another as it is, with a type that says nothing of its decoder. */
static int check_encoded(const WCHAR *from, const WCHAR *path)
{
	const DWORD sound = (DWORD)MF_SOURCE_READER_FIRST_AUDIO_STREAM;
	IMFMediaType *bare = audio_type(&MFAudioFormat_AAC), *stored, *pcm = audio_type(&MFAudioFormat_PCM);
	IMFSourceReader *reader;
	IMFSinkWriter *writer;
	DWORD flags = 0, index, total;
	int count = 0, failed;
	CHECK(MFCreateSourceReaderFromURL(from, NULL, &reader) == S_OK && MFCreateSinkWriterFromURL(path, NULL, NULL, &writer) == S_OK);
	CHECK(IMFSourceReader_GetNativeMediaType(reader, sound, 0, &stored) == S_OK);
	CHECK(IMFSourceReader_SetCurrentMediaType(reader, sound, NULL, stored) == S_OK);
	CHECK(IMFSinkWriter_AddStream(writer, bare, &index) == S_OK && IMFSinkWriter_SetInputMediaType(writer, index, bare, NULL) == S_OK);
	CHECK(IMFSinkWriter_BeginWriting(writer) == S_OK);
	while (!(flags & MF_SOURCE_READERF_ENDOFSTREAM)) {
		IMFSample *sample = NULL;
		CHECK(IMFSourceReader_ReadSample(reader, sound, 0, NULL, &flags, NULL, &sample) == S_OK);
		if (!sample)
			continue;
		CHECK(IMFSinkWriter_WriteSample(writer, index, sample) == S_OK);
		IMFSample_Release(sample);
		++count;
	}
	CHECK(count > 30 && IMFSinkWriter_Finalize(writer) == S_OK);
	IMFSinkWriter_Release(writer);
	IMFSourceReader_Release(reader);
	CHECK(MFCreateSourceReaderFromURL(path, NULL, &reader) == S_OK);
	if ((failed = read_stream(reader, sound, pcm, &count, &total)))
		return failed;
	CHECK(total >= RATE * 2 * 9 / 10);
	IMFSourceReader_Release(reader);
	IMFMediaType_Release(stored);
	IMFMediaType_Release(bare);
	IMFMediaType_Release(pcm);
	return 0;
}

/* ---- a sink of the program ---- */

/* One stream, whose kind of picture or sound is kept by the handler of a stream descriptor. */
static IMFMediaTypeHandler *kept_type;
static IMFPresentationClock *kept_clock;
static LONGLONG last_time = -1;
static DWORD samples, segments, ticks;
static IMFStreamSink stream_face;
static IMFMediaSink sink_face;

static HRESULT WINAPI stream_query(IMFStreamSink *self, REFIID iid, void **out)
{
	*out = IsEqualGUID(iid, &IID_IUnknown) || IsEqualGUID(iid, &IID_IMFMediaEventGenerator) || IsEqualGUID(iid, &IID_IMFStreamSink) ? self : NULL;
	return *out ? S_OK : E_NOINTERFACE;
}

static ULONG WINAPI stream_reference(IMFStreamSink *self) { return 2; }
static ULONG WINAPI stream_release(IMFStreamSink *self) { return 1; }
static HRESULT WINAPI stream_event(IMFStreamSink *self, DWORD flags, IMFMediaEvent **event) { return E_NOTIMPL; }
static HRESULT WINAPI stream_begin_event(IMFStreamSink *self, IMFAsyncCallback *callback, IUnknown *state) { return E_NOTIMPL; }
static HRESULT WINAPI stream_end_event(IMFStreamSink *self, IMFAsyncResult *result, IMFMediaEvent **event) { return E_NOTIMPL; }
static HRESULT WINAPI stream_queue(IMFStreamSink *self, MediaEventType kind, REFGUID extended, HRESULT status, const PROPVARIANT *value) { return E_NOTIMPL; }

static HRESULT WINAPI stream_sink(IMFStreamSink *self, IMFMediaSink **out)
{
	*out = &sink_face;
	return S_OK;
}

static HRESULT WINAPI stream_identifier(IMFStreamSink *self, DWORD *out)
{
	*out = 0;
	return S_OK;
}

static HRESULT WINAPI stream_handler(IMFStreamSink *self, IMFMediaTypeHandler **out)
{
	IMFMediaTypeHandler_AddRef(*out = kept_type);
	return S_OK;
}

static HRESULT WINAPI stream_process(IMFStreamSink *self, IMFSample *sample)
{
	++samples;
	return IMFSample_GetSampleTime(sample, &last_time);
}

static HRESULT WINAPI stream_marker(IMFStreamSink *self, MFSTREAMSINK_MARKER_TYPE kind, const PROPVARIANT *value, const PROPVARIANT *context)
{
	segments += kind == MFSTREAMSINK_MARKER_ENDOFSEGMENT;
	ticks += kind == MFSTREAMSINK_MARKER_TICK && value->vt == VT_I8 && value->hVal.QuadPart == 5 * TENTH;
	return S_OK;
}

static HRESULT WINAPI stream_flush(IMFStreamSink *self) { return S_OK; }

static IMFStreamSinkVtbl stream_table = {stream_query, stream_reference, stream_release, stream_event, stream_begin_event, stream_end_event, stream_queue,
	stream_sink, stream_identifier, stream_handler, stream_process, stream_marker, stream_flush};
static IMFStreamSink stream_face = {&stream_table};

static HRESULT WINAPI sink_query(IMFMediaSink *self, REFIID iid, void **out)
{
	*out = IsEqualGUID(iid, &IID_IUnknown) || IsEqualGUID(iid, &IID_IMFMediaSink) ? self : NULL;
	return *out ? S_OK : E_NOINTERFACE;
}

static ULONG WINAPI sink_reference(IMFMediaSink *self) { return 2; }
static ULONG WINAPI sink_release(IMFMediaSink *self) { return 1; }

static HRESULT WINAPI sink_characteristics(IMFMediaSink *self, DWORD *out)
{
	*out = MEDIASINK_FIXED_STREAMS;
	return S_OK;
}

static HRESULT WINAPI sink_add(IMFMediaSink *self, DWORD identifier, IMFMediaType *type, IMFStreamSink **out) { return MF_E_STREAMSINKS_FIXED; }
static HRESULT WINAPI sink_remove(IMFMediaSink *self, DWORD identifier) { return MF_E_STREAMSINKS_FIXED; }

static HRESULT WINAPI sink_count(IMFMediaSink *self, DWORD *out)
{
	*out = 1;
	return S_OK;
}

static HRESULT WINAPI sink_stream(IMFMediaSink *self, DWORD index, IMFStreamSink **out)
{
	*out = index ? NULL : &stream_face;
	return index ? MF_E_INVALIDINDEX : S_OK;
}

static HRESULT WINAPI sink_set_clock(IMFMediaSink *self, IMFPresentationClock *clock)
{
	if (clock)
		IMFPresentationClock_AddRef(clock);
	if (kept_clock)
		IMFPresentationClock_Release(kept_clock);
	kept_clock = clock;
	return S_OK;
}

static HRESULT WINAPI sink_clock(IMFMediaSink *self, IMFPresentationClock **out) { return E_NOTIMPL; }
static HRESULT WINAPI sink_shutdown(IMFMediaSink *self) { return S_OK; }

static IMFMediaSinkVtbl sink_table = {sink_query, sink_reference, sink_release, sink_characteristics, sink_add, sink_remove, sink_count, sink_stream,
	sink_stream, sink_set_clock, sink_clock, sink_shutdown};
static IMFMediaSink sink_face = {&sink_table};

static int check_sink(void)
{
	MF_SINK_WRITER_STATISTICS seen = {sizeof seen};
	MFCLOCK_STATE state;
	IMFStreamDescriptor *descriptor;
	IMFMediaType *type;
	IMFSinkWriter *writer;
	IMFSample *sample;
	IMFMediaBuffer *buffer;
	DWORD index;
	CHECK(MFCreateMediaType(&type) == S_OK && IMFMediaType_SetGUID(type, &MF_MT_MAJOR_TYPE, &MFMediaType_Audio) == S_OK);
	IMFMediaType_SetGUID(type, &MF_MT_SUBTYPE, &MFAudioFormat_PCM);
	CHECK(MFCreateStreamDescriptor(0, 1, &type, &descriptor) == S_OK && IMFStreamDescriptor_GetMediaTypeHandler(descriptor, &kept_type) == S_OK);
	CHECK(MFCreateSinkWriterFromMediaSink(NULL, NULL, &writer) == E_INVALIDARG);
	CHECK(MFCreateSinkWriterFromMediaSink(&sink_face, NULL, &writer) == S_OK);
	CHECK(IMFSinkWriter_AddStream(writer, type, &index) == MF_E_STREAMSINKS_FIXED);
	CHECK(IMFSinkWriter_SetInputMediaType(writer, 0, type, NULL) == S_OK && IMFSinkWriter_SetInputMediaType(writer, 1, type, NULL) == MF_E_INVALIDSTREAMNUMBER);
	CHECK(MFCreateSample(&sample) == S_OK && MFCreateMemoryBuffer(16, &buffer) == S_OK && IMFMediaBuffer_SetCurrentLength(buffer, 16) == S_OK);
	CHECK(IMFSample_AddBuffer(sample, buffer) == S_OK);
	CHECK(IMFSinkWriter_WriteSample(writer, 0, sample) == MF_E_INVALIDREQUEST);
	CHECK(IMFSinkWriter_BeginWriting(writer) == S_OK && IMFSinkWriter_BeginWriting(writer) == MF_E_INVALIDREQUEST);
	CHECK(kept_clock && IMFPresentationClock_GetState(kept_clock, 0, &state) == S_OK && state == MFCLOCK_STATE_RUNNING);
	for (index = 0; index < 4; ++index)
		CHECK(IMFSample_SetSampleTime(sample, (LONGLONG)index * TENTH) == S_OK && IMFSinkWriter_WriteSample(writer, 0, sample) == S_OK);
	CHECK(samples == 4 && last_time == 3 * TENTH);
	CHECK(IMFSinkWriter_SendStreamTick(writer, 0, 5 * TENTH) == S_OK && ticks == 1);
	CHECK(IMFSinkWriter_GetStatistics(writer, 0, &seen) == S_OK && seen.qwNumSamplesProcessed == 4 && seen.qwByteCountProcessed == 64);
	CHECK(IMFSinkWriter_Finalize(writer) == S_OK && segments == 1 && !kept_clock);
	IMFSinkWriter_Release(writer);
	IMFMediaBuffer_Release(buffer);
	IMFSample_Release(sample);
	IMFMediaTypeHandler_Release(kept_type);
	IMFStreamDescriptor_Release(descriptor);
	IMFMediaType_Release(type);
	return 0;
}

int raven_entry(void)
{
	const WCHAR *line = GetCommandLineW(), *path = line;
	WCHAR name[MAX_PATH], again[MAX_PATH];
	IMFSinkWriter *writer;
	int failed;
	for (; *line; ++line)
		if (*line == L' ')
			path = line + 1;
	CHECK(SUCCEEDED(CoInitializeEx(NULL, COINIT_MULTITHREADED)) && MFStartup(MF_VERSION, MFSTARTUP_FULL) == S_OK);
	CHECK(MFCreateSinkWriterFromURL(NULL, NULL, NULL, &writer) == E_INVALIDARG && !writer);
	lstrcpyW(name, path);
	lstrcatW(name, L".avi");
	if ((failed = check_avi(name)))
		return failed;
	lstrcpyW(name, path);
	lstrcatW(name, L".mp4");
	if ((failed = check_mp4(name)))
		return failed;
	lstrcpyW(again, path);
	lstrcatW(again, L"-again.mp4");
	if ((failed = check_encoded(name, again)))
		return failed;
	if ((failed = check_sink()))
		return failed;
	CHECK(MFShutdown() == S_OK);
	return 0;
}
