/* Music that this program writes itself, played by the performance of dmime.dll: a MIDI file, a wave, instruments of a DLS collection, and a
 * style that follows the chords of a segment. A tool on the way of the messages tells which notes were played and when. The exit code is the
 * line of the first check that failed. */
#define INITGUID
#define COBJMACROS
#include <windows.h>
#include <mmsystem.h>
#include <mmreg.h>
#include <dsound.h>
#include <dmusici.h>
#include <dmusicf.h>
#include <dls1.h>

#define CHECK(condition) do { if (!(condition)) return __LINE__; } while (0)

enum { RATE = 22050 };

DEFINE_GUID(OUR_STYLE, 0x7b1c2d3e, 0x1111, 0x4222, 0x83, 0x33, 0x44, 0x44, 0x55, 0x55, 0x66, 0x01);
DEFINE_GUID(OUR_PART, 0x7b1c2d3e, 0x1111, 0x4222, 0x83, 0x33, 0x44, 0x44, 0x55, 0x55, 0x66, 0x02);

static IDirectMusicPerformance8 *performance;
static IDirectMusicLoader8 *loader;
static HANDLE told;

/* ---- files ---- */

static BYTE file[32768];
static DWORD size;

static void put(const void *data, DWORD length)
{
	memcpy(file + size, data, length);
	size += length;
}

static void put_number(DWORD value) { put(&value, sizeof value); }

/* Begins a chunk, of a type when it is a list, and gives its place. */
static DWORD begin(const char *name, const char *type)
{
	const DWORD at = size;
	put(name, 4);
	put_number(0);
	if (type)
		put(type, 4);
	return at;
}

static void end(DWORD at)
{
	const DWORD length = size - at - 8;
	memcpy(file + at + 4, &length, sizeof length);
	if (size & 1)
		file[size++] = 0;
}

static void put_chunk(const char *name, const void *data, DWORD length)
{
	const DWORD at = begin(name, NULL);
	put(data, length);
	end(at);
}

/* A saw of 220 waves a second. */
static void put_wave(const char *list, DWORD frames)
{
	const WAVEFORMATEX format = {WAVE_FORMAT_PCM, 1, RATE, RATE * 2, 2, 16, 0};
	const DWORD whole = begin(list, list[0] == 'R' ? "WAVE" : "wave");
	DWORD at, index;
	put_chunk("fmt ", &format, 16);
	at = begin("data", NULL);
	for (index = 0; index < frames; ++index) {
		const short value = (short)((index % 100) * 400 - 20000);
		put(&value, sizeof value);
	}
	end(at);
	end(whole);
}

/* ---- the tool ---- */

typedef struct {
	MUSIC_TIME time;
	DWORD channel;
	BYTE note;
} heard;

static heard notes[64];
static volatile LONG note_count, patch_count;

static HRESULT WINAPI tool_query(IDirectMusicTool *self, REFIID iid, void **out)
{
	*out = IsEqualGUID(iid, &IID_IUnknown) || IsEqualGUID(iid, &IID_IDirectMusicTool) ? self : NULL;
	return *out ? S_OK : E_NOINTERFACE;
}

static ULONG WINAPI tool_reference(IDirectMusicTool *self) { return 2; }
static ULONG WINAPI tool_release(IDirectMusicTool *self) { return 1; }
static HRESULT WINAPI tool_init(IDirectMusicTool *self, IDirectMusicGraph *graph) { return S_OK; }
static HRESULT WINAPI tool_delivery(IDirectMusicTool *self, DWORD *type) { return *type = DMUS_PMSGF_TOOL_IMMEDIATE, S_OK; }
static HRESULT WINAPI tool_type_count(IDirectMusicTool *self, DWORD *count) { return *count = 2, S_OK; }

static HRESULT WINAPI tool_types(IDirectMusicTool *self, DWORD **types, DWORD count)
{
	(*types)[0] = DMUS_PMSGT_NOTE;
	if (count > 1)
		(*types)[1] = DMUS_PMSGT_PATCH;
	return S_OK;
}

static HRESULT WINAPI tool_process(IDirectMusicTool *self, IDirectMusicPerformance *from, DMUS_PMSG *message)
{
	if (message->dwType == DMUS_PMSGT_NOTE && note_count < 64) {
		const heard one = {message->mtTime, message->dwPChannel, ((DMUS_NOTE_PMSG *)message)->bMidiValue};
		notes[note_count] = one;
		InterlockedIncrement(&note_count);
	} else if (message->dwType == DMUS_PMSGT_PATCH) {
		InterlockedIncrement(&patch_count);
	}
	return FAILED(IDirectMusicGraph_StampPMsg(message->pGraph, message)) ? DMUS_S_FREE : DMUS_S_REQUEUE;
}

static HRESULT WINAPI tool_flush(IDirectMusicTool *self, IDirectMusicPerformance *from, DMUS_PMSG *message, REFERENCE_TIME time) { return DMUS_S_REQUEUE; }

static IDirectMusicToolVtbl tool_table = {tool_query, tool_reference, tool_release, tool_init, tool_delivery, tool_type_count, tool_types, tool_process, tool_flush};
static IDirectMusicTool tool = {&tool_table};

/* ---- playing ---- */

/* Whether the buffer of a path has any sound in it. */
static BOOL sounds(IDirectMusicAudioPath *path)
{
	IDirectSoundBuffer *buffer;
	void *data;
	DWORD length, index;
	BOOL found = FALSE;
	if (FAILED(IDirectMusicAudioPath_GetObjectInPath(path, DMUS_PCHANNEL_ALL, DMUS_PATH_BUFFER, 0, &GUID_All_Objects, 0, &IID_IDirectSoundBuffer, (void **)&buffer)))
		return FALSE;
	if (SUCCEEDED(IDirectSoundBuffer_Lock(buffer, 0, 0, &data, &length, NULL, NULL, DSBLOCK_ENTIREBUFFER))) {
		for (index = 0; index < length / 2 && !found; ++index)
			found = ((const short *)data)[index] > 500 || ((const short *)data)[index] < -500;
		IDirectSoundBuffer_Unlock(buffer, data, length, NULL, 0);
	}
	IDirectSoundBuffer_Release(buffer);
	return found;
}

/* Plays a segment to its end and gives the time that it began at; it must be heard. */
static int play(IDirectMusicSegment8 *segment, DWORD flags, MUSIC_TIME *start)
{
	const DWORD began = GetTickCount();
	IDirectMusicSegmentState *state;
	IDirectMusicAudioPath *path;
	DMUS_NOTIFICATION_PMSG *note;
	BOOL started = FALSE, ended = FALSE, heard = FALSE, plays = FALSE;
	note_count = patch_count = 0;
	CHECK(IDirectMusicPerformance8_GetDefaultAudioPath(performance, &path) == S_OK);
	CHECK(IDirectMusicPerformance8_PlaySegmentEx(performance, (IUnknown *)segment, NULL, NULL, flags, 0, &state, NULL, NULL) == S_OK);
	while (!ended && GetTickCount() - began < 15000) {
		WaitForSingleObject(told, 20);
		heard |= sounds(path);
		plays |= IDirectMusicPerformance8_IsPlaying(performance, (IDirectMusicSegment *)segment, NULL) == S_OK;
		while (IDirectMusicPerformance8_GetNotificationPMsg(performance, &note) == S_OK) {
			CHECK(IsEqualGUID(&note->guidNotificationType, &GUID_NOTIFICATION_SEGMENT));
			if (note->dwNotificationOption == DMUS_NOTIFICATION_SEGSTART) {
				CHECK(!started && note->punkUser == (IUnknown *)state);
				started = TRUE;
			} else if (note->dwNotificationOption == DMUS_NOTIFICATION_SEGEND) {
				CHECK(started);
				ended = TRUE;
			}
			CHECK(IDirectMusicPerformance8_FreePMsg(performance, (DMUS_PMSG *)note) == S_OK);
		}
	}
	CHECK(ended && plays);
	CHECK(heard);
	CHECK(IDirectMusicSegmentState_GetStartTime(state, start) == S_OK);
	CHECK(IDirectMusicPerformance8_IsPlaying(performance, NULL, state) == S_FALSE);
	IDirectMusicSegmentState_Release(state);
	IDirectMusicAudioPath_Release(path);
	return 0;
}

static HRESULT load(REFCLSID class, REFIID iid, void **out)
{
	DMUS_OBJECTDESC about = {.dwSize = sizeof about, .dwValidData = DMUS_OBJ_CLASS | DMUS_OBJ_MEMORY};
	about.guidClass = *class;
	about.pbMemData = file;
	about.llMemLength = size;
	return IDirectMusicLoader8_GetObject(loader, &about, iid, out);
}

/* ---- the checks ---- */
