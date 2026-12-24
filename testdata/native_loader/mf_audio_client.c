/* The audio renderer of mf.dll plays a second of sound, tells the time of what is heard, and reports the marker at its end. */
#define INITGUID
#define COBJMACROS
#include <windows.h>
#include <cguid.h>
#include <mfapi.h>
#include <mferror.h>
#include <mfidl.h>

#define CHECK(condition) do { if (!(condition)) return __LINE__; } while (0)

enum { RATE = 44100, PIECE = RATE / 10, PIECES = 10 };

static IMFStreamSink *stream;
static IMFPresentationClock *clock_shown;
static int given;

static MediaEventType next_event(HRESULT *status, PROPVARIANT *value)
{
	IMFMediaEvent *event;
	MediaEventType type = MEUnknown;
	if (IMFStreamSink_GetEvent(stream, 0, &event) != S_OK)
		return MEError;
	IMFMediaEvent_GetType(event, &type);
	IMFMediaEvent_GetStatus(event, status);
	IMFMediaEvent_GetValue(event, value);
	IMFMediaEvent_Release(event);
	return type;
}

/* A tenth of a second of a square wave, `number` tenths after `from`. */
static int give_sound(int number, LONGLONG from)
{
	IMFMediaBuffer *buffer;
	IMFSample *sample;
	short *room;
	int index;
	CHECK(MFCreateMemoryBuffer(PIECE * 2, &buffer) == S_OK);
	CHECK(IMFMediaBuffer_Lock(buffer, (BYTE **)&room, NULL, NULL) == S_OK);
	for (index = 0; index < PIECE; ++index)
		room[index] = index / 50 % 2 ? 3000 : -3000;
	IMFMediaBuffer_Unlock(buffer);
	IMFMediaBuffer_SetCurrentLength(buffer, PIECE * 2);
	CHECK(MFCreateSample(&sample) == S_OK && IMFSample_AddBuffer(sample, buffer) == S_OK);
	IMFSample_SetSampleTime(sample, from + number * 1000000LL);
	IMFSample_SetSampleDuration(sample, 1000000);
	CHECK(IMFStreamSink_ProcessSample(stream, sample) == S_OK);
	IMFSample_Release(sample);
	IMFMediaBuffer_Release(buffer);
	return 0;
}

/* Answers the requests of the stream until `wanted` comes. */
static int play_until(MediaEventType wanted, LONGLONG from, HRESULT *status, PROPVARIANT *value)
{
	for (;;) {
		const MediaEventType type = next_event(status, value);
		int line;
		if (type == wanted)
			return 0;
		CHECK(type == MEStreamSinkRequestSample || type == MEStreamSinkStarted);
		if (type == MEStreamSinkStarted || given > PIECES)
			continue;
		if (given < PIECES) {
			if ((line = give_sound(given, from)))
				return line;
		} else {
			PROPVARIANT context;
			context.vt = VT_I4;
			context.lVal = 77;
			CHECK(IMFStreamSink_PlaceMarker(stream, MFSTREAMSINK_MARKER_ENDOFSEGMENT, NULL, &context) == S_OK);
		}
		++given;
	}
}

static int choose_type(void)
{
	IMFMediaTypeHandler *handler;
	IMFMediaType *type, *current;
	DWORD count;
	GUID major;
	CHECK(IMFStreamSink_GetMediaTypeHandler(stream, &handler) == S_OK);
	CHECK(IMFMediaTypeHandler_GetMajorType(handler, &major) == S_OK && IsEqualGUID(&major, &MFMediaType_Audio));
	CHECK(IMFMediaTypeHandler_GetMediaTypeCount(handler, &count) == S_OK && count);
	CHECK(IMFMediaTypeHandler_GetMediaTypeByIndex(handler, 0, &type) == S_OK);
	CHECK(IMFMediaTypeHandler_IsMediaTypeSupported(handler, type, NULL) == S_OK);
	IMFMediaType_Release(type);
	CHECK(IMFMediaTypeHandler_GetCurrentMediaType(handler, &current) == MF_E_NOT_INITIALIZED);
	CHECK(MFCreateMediaType(&type) == S_OK);
	IMFMediaType_SetGUID(type, &MF_MT_MAJOR_TYPE, &MFMediaType_Audio);
	IMFMediaType_SetGUID(type, &MF_MT_SUBTYPE, &MFAudioFormat_AAC);
	CHECK(IMFMediaTypeHandler_IsMediaTypeSupported(handler, type, NULL) == MF_E_INVALIDMEDIATYPE);
	IMFMediaType_SetGUID(type, &MF_MT_SUBTYPE, &MFAudioFormat_PCM);
	IMFMediaType_SetUINT32(type, &MF_MT_AUDIO_NUM_CHANNELS, 1);
	IMFMediaType_SetUINT32(type, &MF_MT_AUDIO_SAMPLES_PER_SECOND, RATE);
	IMFMediaType_SetUINT32(type, &MF_MT_AUDIO_BITS_PER_SAMPLE, 16);
	IMFMediaType_SetUINT32(type, &MF_MT_AUDIO_BLOCK_ALIGNMENT, 2);
	IMFMediaType_SetUINT32(type, &MF_MT_AUDIO_AVG_BYTES_PER_SECOND, RATE * 2);
	CHECK(IMFMediaTypeHandler_SetCurrentMediaType(handler, type) == S_OK);
	CHECK(IMFMediaTypeHandler_GetCurrentMediaType(handler, &current) == S_OK && current == type);
	IMFMediaType_Release(current);
	IMFMediaType_Release(type);
	IMFMediaTypeHandler_Release(handler);
	return 0;
}

static int check_volume(IMFMediaSink *sink)
{
	IMFSimpleAudioVolume *volume;
	IMFAudioStreamVolume *levels;
	UINT32 channels;
	WINBOOL mute;
	float level;
	CHECK(MFGetService((IUnknown *)sink, &MR_POLICY_VOLUME_SERVICE, &IID_IMFSimpleAudioVolume, (void **)&volume) == S_OK);
	CHECK(IMFSimpleAudioVolume_SetMasterVolume(volume, 0.5f) == S_OK);
	CHECK(IMFSimpleAudioVolume_GetMasterVolume(volume, &level) == S_OK && level == 0.5f);
	CHECK(IMFSimpleAudioVolume_SetMute(volume, TRUE) == S_OK && IMFSimpleAudioVolume_GetMute(volume, &mute) == S_OK && mute);
	IMFSimpleAudioVolume_Release(volume);
	CHECK(MFGetService((IUnknown *)sink, &MR_STREAM_VOLUME_SERVICE, &IID_IMFAudioStreamVolume, (void **)&levels) == S_OK);
	CHECK(IMFAudioStreamVolume_GetChannelCount(levels, &channels) == S_OK && channels == 1);
	IMFAudioStreamVolume_Release(levels);
	return 0;
}

/* Prerolled, a second is heard in a second: the clock, whose time is that of the sound, is there when the marker comes. */
static int check_playing(IMFMediaSink *sink)
{
	IMFMediaSinkPreroll *preroll;
	PROPVARIANT value;
	HRESULT status;
	MFTIME time, before;
	int line;
	CHECK(IMFMediaSink_QueryInterface(sink, &IID_IMFMediaSinkPreroll, (void **)&preroll) == S_OK);
	CHECK(IMFMediaSinkPreroll_NotifyPreroll(preroll, 0) == S_OK);
	IMFMediaSinkPreroll_Release(preroll);
	if ((line = play_until(MEStreamSinkPrerolled, 0, &status, &value)))
		return line;
	CHECK(given < PIECES);
	before = MFGetSystemTime();
	CHECK(IMFPresentationClock_Start(clock_shown, 0) == S_OK);
	if ((line = play_until(MEStreamSinkMarker, 0, &status, &value)))
		return line;
	CHECK(status == S_OK && value.vt == VT_I4 && value.lVal == 77);
	CHECK(IMFPresentationClock_GetTime(clock_shown, &time) == S_OK && time >= 9900000);
	CHECK(MFGetSystemTime() - before >= 9000000);
	/* The time goes on after the last sound. */
	Sleep(200);
	CHECK(IMFPresentationClock_GetTime(clock_shown, &before) == S_OK && before > time);
	return 0;
}

/* Paused, the time stands; started elsewhere, it goes on from there and what is too early is not played. */
static int check_moving(void)
{
	PROPVARIANT value;
	HRESULT status;
	MFTIME time, later;
	int line;
	CHECK(IMFPresentationClock_Pause(clock_shown) == S_OK && next_event(&status, &value) == MEStreamSinkPaused);
	CHECK(IMFPresentationClock_GetTime(clock_shown, &time) == S_OK);
	Sleep(100);
	CHECK(IMFPresentationClock_GetTime(clock_shown, &later) == S_OK && later == time);
	given = 0;
	CHECK(IMFPresentationClock_Start(clock_shown, 50000000) == S_OK);
	if ((line = play_until(MEStreamSinkMarker, 45000000, &status, &value)))
		return line;
	CHECK(IMFPresentationClock_GetTime(clock_shown, &time) == S_OK && time >= 54900000 && time < 60000000);
	CHECK(IMFPresentationClock_Stop(clock_shown) == S_OK && next_event(&status, &value) == MEStreamSinkStopped);
	return 0;
}

int raven_entry(void)
{
	IMFPresentationTimeSource *source;
	IMFActivate *activate;
	IMFMediaSink *sink;
	DWORD traits, count;
	int line;
	CHECK(SUCCEEDED(CoInitializeEx(NULL, COINIT_MULTITHREADED)) && MFStartup(MF_VERSION, MFSTARTUP_FULL) == S_OK);
	CHECK(MFCreateAudioRendererActivate(&activate) == S_OK);
	CHECK(IMFActivate_ActivateObject(activate, &IID_IMFMediaSink, (void **)&sink) == S_OK);
	CHECK(IMFMediaSink_GetCharacteristics(sink, &traits) == S_OK && traits == (MEDIASINK_FIXED_STREAMS | MEDIASINK_CAN_PREROLL));
	CHECK(IMFMediaSink_GetStreamSinkCount(sink, &count) == S_OK && count == 1);
	CHECK(IMFMediaSink_GetStreamSinkByIndex(sink, 1, &stream) == MF_E_INVALIDINDEX);
	CHECK(IMFMediaSink_GetStreamSinkByIndex(sink, 0, &stream) == S_OK);
	if ((line = choose_type()) || (line = check_volume(sink)))
		return line;
	CHECK(MFCreatePresentationClock(&clock_shown) == S_OK);
	CHECK(IMFMediaSink_QueryInterface(sink, &IID_IMFPresentationTimeSource, (void **)&source) == S_OK);
	CHECK(IMFPresentationClock_SetTimeSource(clock_shown, source) == S_OK);
	IMFPresentationTimeSource_Release(source);
	CHECK(IMFMediaSink_SetPresentationClock(sink, clock_shown) == S_OK);
	if ((line = check_playing(sink)) || (line = check_moving()))
		return line;
	CHECK(IMFActivate_ShutdownObject(activate) == S_OK);
	CHECK(IMFMediaSink_GetCharacteristics(sink, &traits) == MF_E_SHUTDOWN);
	IMFStreamSink_Release(stream);
	IMFMediaSink_Release(sink);
	IMFPresentationClock_Release(clock_shown);
	IMFActivate_Release(activate);
	CHECK(MFShutdown() == S_OK);
	return 0;
}
