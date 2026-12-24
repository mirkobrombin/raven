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
