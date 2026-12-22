/* The MIDI output: the synthesizer is listed and opened, notes sound and die away, and a stream plays its buffer in its time, reports the
   event that asks for it and hands the buffer back. The exit code names the first check that failed. */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <mmsystem.h>

static volatile LONG opened, closed, done, placed;
static volatile DWORD placed_at;
static HANDLE finished;

static void CALLBACK heard(HMIDIOUT handle, UINT message, DWORD_PTR instance, DWORD_PTR first, DWORD_PTR second)
{
	if (instance != 7)
		return;
	if (message == MOM_OPEN)
		InterlockedIncrement(&opened);
	else if (message == MOM_CLOSE)
		InterlockedIncrement(&closed);
	else if (message == MOM_POSITIONCB) {
		placed_at = ((MIDIHDR *)first)->dwOffset;
		InterlockedIncrement(&placed);
	} else if (message == MOM_DONE) {
		InterlockedIncrement(&done);
		SetEvent(finished);
	}
}

static int notes(void)
{
	static BYTE reset[6] = {0xf0, 0x7e, 0x7f, 0x09, 0x01, 0xf7};
	static MIDIHDR header;
	MIDIOUTCAPSA caps;
	HMIDIOUT output;
	DWORD volume;
	UINT id = 5;
	if (!midiOutGetNumDevs() || midiOutGetDevCapsA(0, &caps, sizeof caps) || caps.wTechnology != MOD_SWSYNTH || !caps.szPname[0])
		return 1;
	if (midiOutOpen(&output, 9, 0, 0, CALLBACK_NULL) != MMSYSERR_BADDEVICEID)
		return 2;
	if (midiOutOpen(&output, MIDI_MAPPER, (DWORD_PTR)heard, 7, CALLBACK_FUNCTION) || opened != 1)
		return 3;
	if (midiOutGetID(output, &id) || id || midiOutSetVolume(output, 0x80004000) || midiOutGetVolume(output, &volume) || volume != 0x80004000)
		return 4;
	if (midiOutShortMsg(output, 0x0000c0) || midiOutShortMsg(output, 0x7f3c90) || midiOutShortMsg(output, 0x003c80))
		return 5;
	header.lpData = (char *)reset;
	header.dwBufferLength = sizeof reset;
	if (midiOutLongMsg(output, &header, sizeof header) != MIDIERR_UNPREPARED || midiOutPrepareHeader(output, &header, sizeof header))
		return 6;
	if (midiOutLongMsg(output, &header, sizeof header) || !(header.dwFlags & MHDR_DONE) || done != 1)
		return 7;
	if (midiOutUnprepareHeader(output, &header, sizeof header) || midiOutReset(output) || midiOutClose(output) || closed != 1)
		return 8;
	return midiOutShortMsg(output, 0x7f3c90) == MMSYSERR_INVALHANDLE ? 0 : 9;
}

static int stream(void)
{
	/* 100 ticks of a millisecond each before the note, 100 more before it ends with a report. */
	static DWORD events[] = {0, 0, MEVT_TEMPO << 24 | 100000, 100, 0, 0x7f4090, 100, 0, MEVT_F_CALLBACK | 0x004080};
	static MIDIHDR header;
	MIDIPROPTIMEDIV division = {sizeof division, 100};
	MMTIME time = {TIME_TICKS};
	HMIDISTRM stream;
	UINT id = MIDI_MAPPER;
	done = 0;
	finished = CreateEventW(NULL, FALSE, FALSE, NULL);
	if (midiStreamOpen(&stream, &id, 1, (DWORD_PTR)heard, 7, CALLBACK_FUNCTION))
		return 20;
	if (midiStreamProperty(stream, (BYTE *)&division, MIDIPROP_SET | MIDIPROP_TIMEDIV))
		return 21;
	header.lpData = (char *)events;
	header.dwBufferLength = header.dwBytesRecorded = sizeof events;
	if (midiOutPrepareHeader((HMIDIOUT)stream, &header, sizeof header) || midiStreamOut(stream, &header, sizeof header))
		return 22;
	if (midiStreamClose(stream) != MIDIERR_STILLPLAYING || WaitForSingleObject(finished, 100) != WAIT_TIMEOUT)
		return 23;
	const DWORD start = GetTickCount();
	if (midiStreamRestart(stream) || WaitForSingleObject(finished, 10000) || GetTickCount() - start < 100)
		return 24;
	if (done != 1 || placed != 1 || placed_at != 24 || !(header.dwFlags & MHDR_DONE) || header.dwFlags & MHDR_INQUEUE)
		return 25;
	if (midiStreamPosition(stream, &time, sizeof time) || time.wType != TIME_TICKS || time.u.ticks < 199 || time.u.ticks > 201)
		return 26;
	if (midiOutUnprepareHeader((HMIDIOUT)stream, &header, sizeof header) || midiStreamStop(stream) || midiStreamClose(stream))
		return 27;
	return 0;
}

int raven_entry(void)
{
	const int failed = notes();
	return failed ? failed : stream();
}
