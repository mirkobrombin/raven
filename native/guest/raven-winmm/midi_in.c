/* SPDX-License-Identifier: MIT
 *
 * The MIDI input and the auxiliary devices, of which there are none: the lists are empty, and no handle can be one of theirs. The texts
 * of the MIDI errors are here too, for both directions.
 */
#include "winmm_private.h"

static MMRESULT missing(UINT id) { return id == MIDI_MAPPER ? MIDIERR_NODEVICE : MMSYSERR_BADDEVICEID; }

EXPORT UINT WINAPI midiInGetNumDevs(void) { return 0; }
EXPORT MMRESULT WINAPI midiInGetDevCapsW(UINT_PTR id, LPMIDIINCAPSW caps, UINT size) { return MMSYSERR_BADDEVICEID; }
EXPORT MMRESULT WINAPI midiInGetDevCapsA(UINT_PTR id, LPMIDIINCAPSA caps, UINT size) { return MMSYSERR_BADDEVICEID; }
EXPORT MMRESULT WINAPI midiInOpen(LPHMIDIIN in, UINT id, DWORD_PTR callback, DWORD_PTR instance, DWORD flags)
{
	if (!in)
		return MMSYSERR_INVALPARAM;
	*in = NULL;
	return missing(id);
}
EXPORT MMRESULT WINAPI midiInClose(HMIDIIN handle) { return MMSYSERR_INVALHANDLE; }
EXPORT MMRESULT WINAPI midiInPrepareHeader(HMIDIIN handle, LPMIDIHDR header, UINT size) { return MMSYSERR_INVALHANDLE; }
EXPORT MMRESULT WINAPI midiInUnprepareHeader(HMIDIIN handle, LPMIDIHDR header, UINT size) { return MMSYSERR_INVALHANDLE; }
EXPORT MMRESULT WINAPI midiInAddBuffer(HMIDIIN handle, LPMIDIHDR header, UINT size) { return MMSYSERR_INVALHANDLE; }
EXPORT MMRESULT WINAPI midiInStart(HMIDIIN handle) { return MMSYSERR_INVALHANDLE; }
EXPORT MMRESULT WINAPI midiInStop(HMIDIIN handle) { return MMSYSERR_INVALHANDLE; }
EXPORT MMRESULT WINAPI midiInReset(HMIDIIN handle) { return MMSYSERR_INVALHANDLE; }
EXPORT MMRESULT WINAPI midiInGetID(HMIDIIN handle, LPUINT id) { return MMSYSERR_INVALHANDLE; }
EXPORT MMRESULT WINAPI midiInMessage(HMIDIIN handle, UINT message, DWORD_PTR first, DWORD_PTR second) { return MMSYSERR_INVALHANDLE; }
EXPORT MMRESULT WINAPI midiInGetErrorTextW(MMRESULT error, LPWSTR text, UINT size) { return midi_error_text(error, text, size); }
EXPORT MMRESULT WINAPI midiInGetErrorTextA(MMRESULT error, LPSTR text, UINT size) { return midi_error_text_ascii(error, text, size); }

/* A thru connection starts at an input. */
EXPORT MMRESULT WINAPI midiConnect(HMIDI input, HMIDIOUT output, LPVOID reserved) { return MMSYSERR_INVALHANDLE; }
EXPORT MMRESULT WINAPI midiDisconnect(HMIDI input, HMIDIOUT output, LPVOID reserved) { return MMSYSERR_INVALHANDLE; }

EXPORT UINT WINAPI auxGetNumDevs(void) { return 0; }
EXPORT MMRESULT WINAPI auxGetDevCapsW(UINT_PTR id, LPAUXCAPSW caps, UINT size) { return MMSYSERR_BADDEVICEID; }
EXPORT MMRESULT WINAPI auxGetDevCapsA(UINT_PTR id, LPAUXCAPSA caps, UINT size) { return MMSYSERR_BADDEVICEID; }
EXPORT MMRESULT WINAPI auxGetVolume(UINT id, LPDWORD volume) { return MMSYSERR_BADDEVICEID; }
EXPORT MMRESULT WINAPI auxSetVolume(UINT id, DWORD volume) { return MMSYSERR_BADDEVICEID; }
EXPORT MMRESULT WINAPI auxOutMessage(UINT id, UINT message, DWORD_PTR first, DWORD_PTR second) { return MMSYSERR_BADDEVICEID; }

MMRESULT midi_error_text(MMRESULT error, WCHAR *text, UINT size)
{
	static const WCHAR *const texts[] = {
		L"The MIDI header is not prepared.", L"The device still plays or records with this buffer.", L"No MIDI map is set.",
		L"The port is still sending data.", L"The MIDI mapper finds no device.", L"The MIDI setup does not match the devices.",
		L"The device was not opened in the mode this call needs.", L"The driver has not finished with the callback."};
	if (error < MIDIERR_BASE || error > MIDIERR_LASTERROR)
		return waveOutGetErrorTextW(error, text, size);
	if (!text || !size)
		return MMSYSERR_INVALPARAM;
	lstrcpynW(text, texts[error - MIDIERR_BASE], (int)size);
	return MMSYSERR_NOERROR;
}

MMRESULT midi_error_text_ascii(MMRESULT error, char *text, UINT size)
{
	WCHAR wide[256];
	if (!text || !size)
		return MMSYSERR_INVALPARAM;
	const MMRESULT result = midi_error_text(error, wide, 256);
	if (!result)
		ascii_from_wide(text, size, wide);
	return result;
}
