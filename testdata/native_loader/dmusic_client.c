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

static int check_midi(void)
{
	/* Three beats of 96 parts at 240 a minute, in three quarters, with program 40. */
	static const BYTE midi[] = {'M', 'T', 'h', 'd', 0, 0, 0, 6, 0, 0, 0, 1, 0, 96, 'M', 'T', 'r', 'k', 0, 0, 0, 43, 0, 0xff, 0x51, 3, 3, 0xd0, 0x90, 0, 0xff, 0x58,
		4, 3, 2, 24, 8, 0, 0xc0, 40, 0, 0x90, 60, 100, 96, 60, 0, 0, 64, 100, 96, 0x80, 64, 0, 0, 0x90, 67, 100, 96, 67, 0, 0, 0xff, 0x2f, 0};
	IDirectMusicSegment8 *segment;
	DMUS_TIMESIGNATURE signature = {0};
	DMUS_TEMPO_PARAM tempo = {0};
	MUSIC_TIME length = 0, start = 0;
	REFERENCE_TIME first, second;
	int line;
	size = 0;
	put(midi, sizeof midi);
	CHECK(load(&CLSID_DirectMusicSegment, &IID_IDirectMusicSegment8, (void **)&segment) == S_OK);
	CHECK(IDirectMusicSegment8_GetLength(segment, &length) == S_OK && length == 3 * DMUS_PPQ);
	CHECK(IDirectMusicSegment8_GetParam(segment, &GUID_TempoParam, ~0u, 0, 0, NULL, &tempo) == S_OK && tempo.dblTempo == 240.0);
	CHECK(IDirectMusicSegment8_GetParam(segment, &GUID_TimeSignature, ~0u, 0, 0, NULL, &signature) == S_OK);
	CHECK(signature.bBeatsPerMeasure == 3 && signature.bBeat == 4);
	CHECK(IDirectMusicSegment8_SetParam(segment, &GUID_StandardMIDIFile, ~0u, 0, 0, performance) == S_OK);
	CHECK(IDirectMusicSegment8_Download(segment, (IUnknown *)performance) == S_OK);
	if ((line = play(segment, 0, &start)))
		return line;
	CHECK(note_count == 3 && patch_count == 1);
	CHECK(notes[0].note == 60 && notes[1].note == 64 && notes[2].note == 67);
	CHECK(notes[0].time == start && notes[1].time == start + DMUS_PPQ && notes[2].time == start + 2 * DMUS_PPQ);
	/* A beat was a quarter of a second. */
	CHECK(IDirectMusicPerformance8_MusicToReferenceTime(performance, notes[0].time, &first) == S_OK);
	CHECK(IDirectMusicPerformance8_MusicToReferenceTime(performance, notes[1].time, &second) == S_OK);
	CHECK(second - first > 2480000 && second - first < 2520000);
	IDirectMusicSegment8_Release(segment);
	return 0;
}

static int check_wave(void)
{
	WCHAR folder[MAX_PATH], path[MAX_PATH], name[32], missing[] = L"raven-none.wav";
	IDirectMusicSegment8 *segment, *again;
	IDirectMusicObject *object;
	DMUS_OBJECTDESC about = {.dwSize = sizeof about};
	HANDLE out;
	DWORD written;
	MUSIC_TIME start;
	int line;
	size = 0;
	put_wave("RIFF", RATE / 4);
	CHECK(GetTempPathW(MAX_PATH, folder));
	wsprintfW(name, L"raven-saw-%u.wav", GetCurrentProcessId());
	lstrcpyW(path, folder);
	lstrcatW(path, name);
	CHECK((out = CreateFileW(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL)) != INVALID_HANDLE_VALUE);
	CHECK(WriteFile(out, file, size, &written, NULL) && written == size && CloseHandle(out));
	CHECK(IDirectMusicLoader8_SetSearchDirectory(loader, &GUID_DirectMusicAllTypes, folder, FALSE) == S_OK);
	CHECK(IDirectMusicLoader8_LoadObjectFromFile(loader, &CLSID_DirectMusicSegment, &IID_IDirectMusicSegment8, missing, (void **)&segment) == DMUS_E_LOADER_FAILEDOPEN);
	CHECK(IDirectMusicLoader8_LoadObjectFromFile(loader, &CLSID_DirectMusicSegment, &IID_IDirectMusicSegment8, name, (void **)&segment) == S_OK);
	/* The loader keeps what it has read until it is told to forget it. */
	CHECK(IDirectMusicLoader8_LoadObjectFromFile(loader, &CLSID_DirectMusicSegment, &IID_IDirectMusicSegment8, name, (void **)&again) == S_OK && again == segment);
	IDirectMusicSegment8_Release(again);
	CHECK(IDirectMusicLoader8_EnumObject(loader, &CLSID_DirectMusicSegment, 0, &about) == S_OK && about.dwValidData & DMUS_OBJ_LOADED);
	CHECK(IDirectMusicSegment8_QueryInterface(segment, &IID_IDirectMusicObject, (void **)&object) == S_OK);
	CHECK(IDirectMusicLoader8_ReleaseObject(loader, object) == S_OK && IDirectMusicLoader8_ReleaseObject(loader, object) == S_FALSE);
	IDirectMusicObject_Release(object);
	CHECK(IDirectMusicSegment8_Download(segment, (IUnknown *)performance) == S_OK);
	if ((line = play(segment, DMUS_SEGF_SECONDARY, &start)))
		return line;
	CHECK(!note_count);
	IDirectMusicSegment8_Release(segment);
	CHECK(DeleteFileW(path));
	return 0;
}

static int check_collection(void)
{
	const DLSHEADER header = {1};
	const INSTHEADER about = {1, {0, 5}};
	const RGNHEADER range = {{0, 127}, {0, 127}, 0, 0};
	const WAVELINK link = {0, 0, WAVELINK_CHANNEL_LEFT, 0};
	const POOLTABLE table = {sizeof table, 1};
	const DWORD none = 0;
	DMUS_OBJECTDESC wanted = {.dwSize = sizeof wanted, .dwValidData = DMUS_OBJ_CLASS | DMUS_OBJ_OBJECT};
	IDirectMusicCollection *collection;
	IDirectMusicInstrument *instrument;
	IDirectMusicDownloadedInstrument *downloaded;
	IDirectMusicPort *port;
	WCHAR name[64];
	DWORD whole, list, one, regions, region, info, group, channel, patch = 0;
	size = 0;
	whole = begin("RIFF", "DLS ");
	put_chunk("colh", &header, sizeof header);
	list = begin("LIST", "lins");
	one = begin("LIST", "ins ");
	put_chunk("insh", &about, sizeof about);
	regions = begin("LIST", "lrgn");
	region = begin("LIST", "rgn ");
	put_chunk("rgnh", &range, sizeof range);
	put_chunk("wlnk", &link, sizeof link);
	end(region);
	end(regions);
	info = begin("LIST", "INFO");
	put_chunk("INAM", "Saw", 4);
	end(info);
	end(one);
	end(list);
	list = begin("ptbl", NULL);
	put(&table, sizeof table);
	put(&none, sizeof none);
	end(list);
	list = begin("LIST", "wvpl");
	put_wave("LIST", 2000);
	end(list);
	end(whole);
	CHECK(load(&CLSID_DirectMusicCollection, &IID_IDirectMusicCollection, (void **)&collection) == S_OK);
	CHECK(IDirectMusicCollection_EnumInstrument(collection, 0, &patch, name, 64) == S_OK && patch == 5 && !lstrcmpW(name, L"Saw"));
	CHECK(IDirectMusicCollection_EnumInstrument(collection, 1, &patch, name, 64) == S_FALSE);
	CHECK(IDirectMusicCollection_GetInstrument(collection, 6, &instrument) == DMUS_E_INVALIDPATCH);
	CHECK(IDirectMusicCollection_GetInstrument(collection, 5, &instrument) == S_OK);
	CHECK(IDirectMusicInstrument_SetPatch(instrument, 7) == S_OK && IDirectMusicInstrument_GetPatch(instrument, &patch) == S_OK && patch == 7);
	CHECK(IDirectMusicPerformance8_DownloadInstrument(performance, instrument, 0, &downloaded, NULL, 0, &port, &group, &channel) == S_OK);
	CHECK(group == 1 && channel == 0);
	CHECK(IDirectMusicPort_UnloadInstrument(port, downloaded) == S_OK);
	IDirectMusicDownloadedInstrument_Release(downloaded);
	IDirectMusicPort_Release(port);
	IDirectMusicInstrument_Release(instrument);
	IDirectMusicCollection_Release(collection);
	/* The sounds of General MIDI are always there. */
	wanted.guidClass = CLSID_DirectMusicCollection;
	wanted.guidObject = GUID_DefaultGMCollection;
	CHECK(IDirectMusicLoader8_GetObject(loader, &wanted, &IID_IDirectMusicCollection, (void **)&collection) == S_OK);
	CHECK(IDirectMusicCollection_GetInstrument(collection, 0, &instrument) == S_OK);
	IDirectMusicInstrument_Release(instrument);
	IDirectMusicCollection_Release(collection);
	return 0;
}

static DWORD begin_track(REFCLSID class, const char *name)
{
	DMUS_IO_TRACK_HEADER header = {.dwPosition = 0, .dwGroup = 1};
	const DWORD at = begin("RIFF", "DMTK");
	header.guidClassID = *class;
	memcpy(&header.fccType, name, 4);
	put_chunk("trkh", &header, sizeof header);
	return at;
}

static const DMUS_CHORD_KEY c_major = {.bSubChordCount = 1, .SubChordList = {{0x91, 0xab5ab5, 0xffffff, 0xffffffff, 0, 0}}, .dwScale = 0xab5ab5};

static void put_chord(MUSIC_TIME time, BYTE root)
{
	DMUS_IO_CHORD header = {.mtTime = time};
	DMUS_SUBCHORD sub = c_major.SubChordList[0];
	const DWORD at = begin("crdb", NULL);
	sub.bChordRoot = root;
	put_number(sizeof header);
	put(&header, sizeof header);
	put_number(1);
	put_number(sizeof sub);
	put(&sub, sizeof sub);
	end(at);
}

/* A style of one measure with a note on the first beat and one on the third, for a segment whose chord is a tone higher in the second measure. */
static int check_style(void)
{
	const DMUS_IO_TIMESIG signature = {4, 4, 4};
	const DMUS_IO_STYLE style = {{4, 4, 4}, 240.0};
	DMUS_IO_STYLEPART part = {.timeSig = signature, .wNbrMeasures = 1, .bPlayModeFlags = DMUS_PLAYMODE_ALWAYSPLAY};
	DMUS_IO_STYLENOTE note = {.dwVariation = 1, .mtDuration = DMUS_PPQ / 2, .bVelocity = 100};
	const DMUS_IO_PATTERN pattern = {.timeSig = signature, .bGrooveBottom = 1, .bGrooveTop = 100, .wNbrMeasures = 1};
	DMUS_IO_PARTREF named = {.dwPChannel = 3};
	const DMUS_IO_SEGMENT_HEADER header = {.mtLength = 8 * DMUS_PPQ};
	DMUS_IO_REFERENCE reference = {.dwValidData = DMUS_OBJ_CLASS | DMUS_OBJ_OBJECT};
	DMUS_TEMPO_PARAM tempo = {0, 240.0};
	DMUS_OBJECTDESC about = {.dwSize = sizeof about, .dwValidData = DMUS_OBJ_CLASS | DMUS_OBJ_OBJECT | DMUS_OBJ_MEMORY};
	static BYTE kept[4096];
	IDirectMusicSegment8 *segment;
	IDirectMusicStyle *found;
	DMUS_CHORD_KEY chord = c_major;
	DMUS_TIMESIGNATURE time;
	DWORD whole, list, inner, track, count, index, scale = 0xab5ab5;
	MUSIC_TIME start, next = 0;
	BYTE low, high;
	int line;
	part.guidPartID = named.guidPartID = OUR_PART;
	part.dwVariationChoices[0] = 1;
	size = 0;
	whole = begin("RIFF", "DMST");
	put_chunk("styh", &style, sizeof style);
	put_chunk("guid", &OUR_STYLE, sizeof OUR_STYLE);
	list = begin("LIST", "part");
	put_chunk("prth", &part, sizeof part);
	inner = begin("note", NULL);
	put_number(sizeof note);
	/* The first tone of the chord in the fifth octave, then the second one. */
	note.wMusicValue = 0x5000;
	put(&note, sizeof note);
	note.mtGridStart = 2 * DMUS_PPQ;
	note.wMusicValue = 0x5100;
	put(&note, sizeof note);
	end(inner);
	end(list);
	list = begin("LIST", "pttn");
	put_chunk("ptnh", &pattern, sizeof pattern);
	inner = begin("LIST", "pref");
	put_chunk("prfc", &named, sizeof named);
	end(inner);
	end(list);
	end(whole);
	/* The loader learns of the style without reading it, and finds it for the segment. */
	memcpy(kept, file, size);
	about.guidClass = CLSID_DirectMusicStyle;
	about.guidObject = OUR_STYLE;
	about.pbMemData = kept;
	about.llMemLength = size;
	CHECK(IDirectMusicLoader8_SetObject(loader, &about) == S_OK);
	size = 0;
	whole = begin("RIFF", "DMSG");
	put_chunk("segh", &header, sizeof header);
	list = begin("LIST", "trkl");
	track = begin_track(&CLSID_DirectMusicChordTrack, "cord");
	inner = begin("LIST", "cord");
	put_chunk("crdh", &scale, sizeof scale);
	put_chord(0, 0);
	put_chord(4 * DMUS_PPQ, 2);
	end(inner);
	end(track);
	track = begin_track(&CLSID_DirectMusicStyleTrack, "sttr");
	inner = begin("LIST", "sttr");
	index = begin("LIST", "strf");
	put_chunk("stmp", &(DWORD){0}, sizeof(DWORD));
	count = begin("LIST", "DMRF");
	reference.guidClassID = CLSID_DirectMusicStyle;
	put_chunk("refh", &reference, sizeof reference);
	put_chunk("guid", &OUR_STYLE, sizeof OUR_STYLE);
	end(count);
	end(index);
	end(inner);
	end(track);
	end(list);
	end(whole);
	CHECK(load(&CLSID_DirectMusicSegment, &IID_IDirectMusicSegment8, (void **)&segment) == S_OK);
	CHECK(IDirectMusicSegment8_GetParam(segment, &GUID_IDirectMusicStyle, ~0u, 0, 0, NULL, &found) == S_OK);
	CHECK(IDirectMusicStyle_GetTimeSignature(found, &time) == S_OK && time.bBeatsPerMeasure == 4 && time.wGridsPerBeat == 4);
	IDirectMusicStyle_Release(found);
	CHECK(IDirectMusicSegment8_GetParam(segment, &GUID_ChordParam, ~0u, 0, DMUS_PPQ, &next, &chord) == S_OK);
	CHECK(next == 3 * DMUS_PPQ && chord.bSubChordCount == 1 && !chord.SubChordList[0].bChordRoot);
	CHECK(IDirectMusicPerformance8_MusicToMIDI(performance, 0x5000, &chord, DMUS_PLAYMODE_ALWAYSPLAY, 0, &low) == S_OK);
	CHECK(IDirectMusicPerformance8_MusicToMIDI(performance, 0x5100, &chord, DMUS_PLAYMODE_ALWAYSPLAY, 0, &high) == S_OK && high == low + 4);
	CHECK(IDirectMusicPerformance8_SetParam(performance, &GUID_TempoParam, ~0u, 0, 0, &tempo) == S_OK);
	if ((line = play(segment, 0, &start)))
		return line;
	CHECK(note_count == 4);
	for (index = 0; index < 4; ++index)
		CHECK(notes[index].channel == 3 && notes[index].time == start + (MUSIC_TIME)index * 2 * DMUS_PPQ);
	CHECK(notes[0].note == low && notes[1].note == high && notes[2].note == low + 2);
	/* The third above D in this scale is a small one. */
	CHECK(notes[3].note == low + 5 || notes[3].note == low + 6);
	IDirectMusicSegment8_Release(segment);
	return 0;
}

static int check_ports(void)
{
	IDirectMusic8 *music;
	DMUS_PORTCAPS caps = {.dwSize = sizeof caps};
	DMUS_CLOCKINFO clock = {.dwSize = sizeof clock};
	GUID usual;
	CHECK(CoCreateInstance(&CLSID_DirectMusic, NULL, CLSCTX_INPROC_SERVER, &IID_IDirectMusic8, (void **)&music) == S_OK);
	CHECK(IDirectMusic8_EnumPort(music, 0, &caps) == S_OK && caps.dwClass == DMUS_PC_OUTPUTCLASS && caps.dwFlags & DMUS_PC_DLS);
	CHECK(IDirectMusic8_GetDefaultPort(music, &usual) == S_OK && IsEqualGUID(&usual, &caps.guidPort));
	CHECK(IDirectMusic8_EnumMasterClock(music, 0, &clock) == S_OK);
	IDirectMusic8_Release(music);
	return 0;
}

int raven_entry(void)
{
	IDirectMusicGraph *graph;
	const GUID segments = GUID_NOTIFICATION_SEGMENT;
	int line;
	CHECK(SUCCEEDED(CoInitializeEx(NULL, COINIT_MULTITHREADED)) && (told = CreateEventW(NULL, FALSE, FALSE, NULL)));
	CHECK(CoCreateInstance(&CLSID_DirectMusicLoader, NULL, CLSCTX_INPROC_SERVER, &IID_IDirectMusicLoader8, (void **)&loader) == S_OK);
	CHECK(CoCreateInstance(&CLSID_DirectMusicPerformance, NULL, CLSCTX_INPROC_SERVER, &IID_IDirectMusicPerformance8, (void **)&performance) == S_OK);
	CHECK(CoCreateInstance(&CLSID_DirectMusicGraph, NULL, CLSCTX_INPROC_SERVER, &IID_IDirectMusicGraph, (void **)&graph) == S_OK);
	CHECK(IDirectMusicPerformance8_InitAudio(performance, NULL, NULL, GetDesktopWindow(), DMUS_APATH_SHARED_STEREOPLUSREVERB, 64, DMUS_AUDIOF_ALL, NULL) == S_OK);
	CHECK(IDirectMusicGraph_InsertTool(graph, &tool, NULL, 0, 0) == S_OK && IDirectMusicPerformance8_SetGraph(performance, graph) == S_OK);
	CHECK(IDirectMusicPerformance8_SetNotificationHandle(performance, told, 0) == S_OK);
	CHECK(IDirectMusicPerformance8_AddNotificationType(performance, &segments) == S_OK);
	if ((line = check_ports()) || (line = check_midi()) || (line = check_wave()) || (line = check_collection()) || (line = check_style()))
		return line;
	CHECK(IDirectMusicPerformance8_CloseDown(performance) == S_OK);
	IDirectMusicGraph_Release(graph);
	CHECK(!IDirectMusicPerformance8_Release(performance));
	IDirectMusicLoader8_Release(loader);
	return 0;
}
