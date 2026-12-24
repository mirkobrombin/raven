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
