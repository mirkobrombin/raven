/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* XACT: sounds made with its tool, which a program plays by the names of their cues. A cue plays one of its sounds, a sound the events of its tracks, and an event plays a
 * wave of a wave bank, one source voice of the XAudio2 engine beside it here. One lock guards an engine and all it made. A thread moves the cues on every few milliseconds:
 * the callbacks of the voices only leave marks for it, since they run under the lock of the audio engine, which the calls here take while they hold their own. */
#ifndef RAVEN_XACT_PRIVATE_H
#define RAVEN_XACT_PRIVATE_H

#include "xaudio2_private.h"
#include "xact_types.h"

typedef struct xact_engine xact_engine;
typedef struct xact_sound_bank xact_sound_bank;
typedef struct xact_wave_bank xact_wave_bank;
typedef struct xact_cue xact_cue;
typedef struct xact_wave xact_wave;

/* ---- reading the files ---- */

typedef struct reader {
	const BYTE *start, *at, *end;
	BOOL bad;
} reader;

/* Past the end a reader gives zeros and is bad from there on. */
static inline UINT32 take(reader *from, UINT32 bytes)
{
	UINT32 value = 0;
	if (from->bad || (SIZE_T)(from->end - from->at) < bytes) {
		from->bad = TRUE;
		return 0;
	}
	memcpy(&value, from->at, bytes);
	from->at += bytes;
	return value;
}
static inline float take_float(reader *from)
{
	const UINT32 bits = take(from, 4);
	float value;
	memcpy(&value, &bits, 4);
	return value;
}
static inline void skip(reader *from, UINT32 bytes)
{
	if ((SIZE_T)(from->end - from->at) < bytes)
		from->bad = TRUE;
	else
		from->at += bytes;
}
static inline void go_to(reader *from, UINT32 offset)
{
	if (offset > (SIZE_T)(from->end - from->start))
		from->bad = TRUE;
	else
		from->at = from->start + offset;
}

/* Memory that goes away with what it belongs to. */
typedef struct arena {
	struct arena *next;
} arena;
void *arena_take(arena **from, SIZE_T size);
void arena_free(arena **all);

/* ---- the settings of a project ---- */

typedef struct category {
	const char *name;
	BYTE limit, behaviour;
	WORD fade_in, fade_out, parent;
	/* What its maker set, and what the program sets. */
	float volume, wanted;
	UINT32 instances;
} category;

enum { VARIABLE_PUBLIC = 1, VARIABLE_READ_ONLY = 2, VARIABLE_OF_CUE = 4 };
typedef struct variable {
	const char *name;
	BYTE flags;
	float initial, low, high, value;
} variable;

/* A curve moves a parameter with a variable: volumes are hundredths of a decibel, pitches of a semitone. */
enum { CURVE_VOLUME, CURVE_PITCH, CURVE_REVERB, CURVE_FREQUENCY, CURVE_Q, CURVE_EFFECT };
typedef struct curve_point {
	float x, y;
	BYTE shape;
} curve_point;
typedef struct curve {
	UINT32 code;
	WORD variable, parameter;
	BYTE count;
	curve_point *points;
} curve;

typedef struct effect_parameter {
	float value, low, high;
} effect_parameter;
typedef struct preset {
	UINT32 code;
	WORD count;
	effect_parameter *parameters;
} preset;

typedef struct settings {
	arena *memory;
	WORD category_count, variable_count, curve_count, preset_count;
	category *categories;
	variable *variables;
	curve *curves;
	preset *presets;
} settings;

HRESULT read_settings(settings *out, const void *data, UINT32 size);
/* The settings and the sound banks hold a sum of what follows it. */
BOOL has_right_sum(const BYTE *data, UINT32 size);
/* What a byte of volume stands for, as a factor: 255 is 6 decibels. */
float volume_of(UINT32 byte);
float curve_at(const curve *self, float x);

/* ---- sound banks ---- */

typedef struct codes {
	BYTE count;
	UINT32 *codes;
} codes;

enum { EVENT_STOP = 0, EVENT_WAVE = 1, EVENT_WAVES = 3, EVENT_WAVE_VARIED = 4, EVENT_WAVES_VARIED = 6, EVENT_PITCH = 7, EVENT_VOLUME = 8, EVENT_MARKER = 9, EVENT_PITCH_AGAIN = 16, EVENT_VOLUME_AGAIN = 17,
	EVENT_MARKER_AGAIN = 18 };
enum { ORDER_FROM_FIRST, ORDER_FROM_ANY, ANY, ANY_BUT_LAST, SHUFFLED };

/* How likely a choice of a table is, and whether this round of a shuffled one had it. */
typedef struct odds {
	BYTE low, weight;
	BOOL taken;
} odds;
typedef struct choice {
	odds odds;
	WORD wave;
	BYTE bank;
} choice;

enum {
	VARIES_VOLUME_BY = 0x0001,
	VARIES_PITCH_BY = 0x0004,
	VARIES_FREQUENCY_BY = 0x0010,
	VARIES_Q_BY = 0x0040,
	VARIES_PITCH_AGAIN = 0x0100,
	VARIES_VOLUME_AGAIN = 0x0200,
	VARIES_FILTER_AGAIN = 0x0c00,
	VARIES_PITCH = 0x1000,
	VARIES_VOLUME = 0x2000,
	VARIES_FILTER = 0xc000,
};

typedef struct event {
	BYTE type;
	UINT32 time;
	WORD random_time;
	union {
		struct {
			BYTE loops, order;
			WORD count;
			choice *choices;
			/* Taken last, or XACT_NONE; every cue of the bank goes on from it. */
			WORD last;
			BOOL another_on_loop;
			SHORT low_pitch, high_pitch;
			float low_volume, high_volume, low_frequency, high_frequency, low_q, high_q;
			WORD varies;
		} wave;
		struct {
			BOOL is_ramp, adds, is_random;
			float first, second, slope;
			WORD duration, times, every;
		} value;
		struct {
			BOOL at_once, whole_cue;
		} stop;
		struct {
			DWORD marker;
			WORD times, every;
		} marker;
	};
} event;

enum { NO_FILTER = 0xff };
typedef struct track {
	float volume;
	BYTE filter, q;
	WORD frequency;
	codes curves;
	BYTE count;
	event *events;
} track;

typedef struct sound {
	UINT32 code;
	WORD category;
	float volume;
	SHORT pitch;
	BYTE priority, track_count;
	codes curves, presets;
	track *tracks;
} sound;

typedef struct cue_choice {
	odds odds;
	sound *sound;
	float low, high;
	UINT32 linger;
} cue_choice;

enum { LIMIT_FAILS, LIMIT_QUEUES, LIMIT_REPLACES_OLDEST, LIMIT_REPLACES_QUIETEST, LIMIT_REPLACES_LOWEST };
typedef struct cue_data {
	const char *name;
	BYTE limit, behaviour, order, instances;
	WORD fade_in, fade_out;
	BOOL interactive;
	WORD variable, count, last;
	cue_choice *choices;
} cue_data;

struct xact_sound_bank {
	xact_sound_bank_face face;
	xact_engine *engine;
	xact_sound_bank *next;
	arena *memory;
	void *managed;
	WORD cue_count, sound_count;
	BYTE wave_bank_count;
	const char **wave_banks;
	cue_data *cues;
	sound *sounds;
	xact_cue *playing;
};

HRESULT read_sound_bank(xact_sound_bank *out, const void *data, UINT32 size);
HRESULT make_sound_bank(xact_engine *engine, const void *data, UINT32 size, UINT32 flags, xact_sound_bank_face **out);
void destroy_sound_bank(xact_sound_bank *gone);

/* ---- wave banks ---- */

struct xact_wave_bank {
	xact_wave_bank_face face;
	xact_engine *engine;
	xact_wave_bank *next;
	void *managed;
	/* The whole bank in memory, or the file it is read from. */
	const BYTE *data;
	UINT32 size;
	HANDLE file;
	UINT32 file_offset;
	DWORD flags, count;
	char name[WAVE_NAME + 1];
	xact_entry *entries;
	char *names;
	/* For each wave the bytes decoded after each of its packets. */
	UINT32 **seek_tables, *seek_counts;
};

HRESULT make_memory_bank(xact_engine *engine, const void *data, UINT32 size, UINT32 flags, xact_wave_bank_face **out);
HRESULT make_streaming_bank(xact_engine *engine, const xact_streaming *from, xact_wave_bank_face **out);
void destroy_wave_bank(xact_wave_bank *gone);
xact_wave_bank *bank_named(xact_engine *engine, const char *name);

/* ---- waves ---- */

/* The samples a wave plays: in memory, or in a file from which they are read a piece at a time. */
typedef struct wave_source {
	xact_entry entry;
	const BYTE *data;
	HANDLE file;
	UINT32 file_offset;
	const UINT32 *seek_table;
	UINT32 seek_count;
} wave_source;

enum { PIECES = 3 };
typedef struct wave_piece {
	BYTE *memory;
} wave_piece;

typedef struct wave_reading {
	wave_piece pieces[PIECES];
	UINT32 piece_size, next;
	/* Where the wave is read from now, and the piece under way. */
	UINT32 at, lead, wanted;
	OVERLAPPED state;
	BOOL under_way, finished, whole;
} wave_reading;

struct xact_wave {
	xact_wave_face face;
	IXAudio2VoiceCallback callback;
	xact_engine *engine;
	xact_wave *next;
	xact_wave_bank *bank;
	xact_cue *cue;
	WORD index;
	wave_source source;
	void *managed;
	IXAudio2SourceVoice *voice;
	wave_reading *reading;
	DWORD state, flags;
	BYTE loops, loops_left;
	/* Marks of the audio thread. */
	volatile LONG ended, looped, pieces_done;
	UINT32 loops_told;
	SHORT pitch;
	float volume;
	/* Its owner may be the program, a cue, or nobody, and then it goes when it ends. */
	BOOL unowned;
};

/* A wave with the filter it needs and a send to the reverb, both only for cues. */
HRESULT make_wave(xact_engine *engine, const wave_source *source, xact_wave_bank *bank, UINT32 index, UINT32 flags, UINT32 offset, BYTE loops, BOOL filtered, BOOL reverberant, xact_wave **out);
HRESULT wave_of_bank(xact_wave_bank *bank, UINT32 index, UINT32 flags, UINT32 offset, BYTE loops, BOOL filtered, BOOL reverberant, xact_wave **out);
void destroy_wave(xact_wave *gone);
void play_wave(xact_wave *self);
void stop_wave(xact_wave *self, BOOL at_once);
void pause_wave(xact_wave *self, BOOL pause);
void set_wave_sound(xact_wave *self, float volume, float pitch);
HRESULT set_wave_matrix(xact_wave *self, UINT32 from, UINT32 to, const float *matrix);
void set_wave_filter(xact_wave *self, BYTE type, float frequency, float q);
void set_wave_reverb(xact_wave *self, float level);
void move_wave(xact_wave *self);
UINT32 wave_length(const xact_entry *entry);
/* The number that stands for the block and the bytes of a second of WMA in a format, or XACT_NONE, and the packets of such a wave. */
UINT32 wma_block_code(UINT32 block, UINT32 rate);
UINT32 wma_packets(const xact_entry *entry);

/* ---- cues ---- */

typedef struct live_event {
	UINT32 time;
	UINT32 times_left;
	BOOL done;
	/* Of an event that plays waves: the wave, which of the choices, how often it is played again, and what was drawn for it. */
	xact_wave *wave;
	WORD choice;
	BYTE loops_left;
	float pitch, volume, frequency, q;
} live_event;

typedef struct live_track {
	live_event *events;
	/* What the events of pitch and volume made of them. */
	float pitch, volume;
} live_track;

enum { SOUND_PLAYS, SOUND_FADES_IN, SOUND_FADES_OUT, SOUND_RELEASES };
typedef struct live_sound {
	sound *of;
	WORD choice, category;
	/* Whether its waves have all ended. */
	BOOL over;
	int state;
	/* On the clock of its cue: when it began, and when its fade or its release did. */
	UINT32 begun, fade_start, fade_length;
	/* The loudest of its waves, when one has to give way. */
	float loudness;
	live_track tracks[];
} live_sound;

struct xact_cue {
	xact_cue_face face;
	xact_sound_bank *bank;
	xact_cue *next;
	WORD index;
	cue_data *data;
	/* What it plays, and what an interactive one goes on with for a while. Both stay until the program lets go of the cue, or has the engine do its work. */
	live_sound *sound, *leaving;
	/* The choice an interactive one has made last. */
	WORD chosen;
	DWORD state;
	BOOL unowned, counted;
	float *variables;
	/* Milliseconds it has played, and when the last of them was counted. */
	UINT32 elapsed, last;
	UINT32 matrix_from, matrix_to;
	float *matrix;
	void *sends;
};

HRESULT make_cue(xact_sound_bank *bank, UINT32 index, UINT32 flags, LONG offset, xact_cue **out);
HRESULT play_cue(xact_cue *self);
void stop_cue(xact_cue *self, BOOL at_once);
void pause_cue(xact_cue *self, BOOL pause);
void destroy_cue(xact_cue *gone);
void move_cue(xact_cue *self);
/* Lets go of the sounds of a cue that nobody hears any more. */
void clean_cue(xact_cue *self);

/* ---- the engine ---- */

typedef struct pending_notice {
	struct pending_notice *next;
	xact_notice notice;
} pending_notice;
typedef struct wanted_notice {
	struct wanted_notice *next;
	xact_wanted_notice wanted;
} wanted_notice;

struct xact_engine {
	xact_engine_face face;
	/* Whether it is of 2.0, of 2.0 to 2.4, and of any of the second version. */
	BOOL is_oldest, is_first, is_second;
	/* The one interface it has beside that of every object, or NULL for any of the third version. */
	const GUID *iid;
	LONG held;
	CRITICAL_SECTION lock;
	BOOL running;
	settings settings;
	void *managed;
	xact_read_file read_file;
	xact_read_result read_result;
	xact_notice_callback callback;
	engine *audio;
	voice *mastering;
	IXAudio2SubmixVoice *reverb;
	BOOL own_mastering;
	xact_sound_bank *sound_banks;
	xact_wave_bank *wave_banks;
	xact_wave *waves;
	wanted_notice *wanted;
	pending_notice *pending, **last_pending;
	HANDLE thread, quit;
	/* While the lists are gone through, what there is to tell waits. */
	BOOL moving;
	/* What the reverb was last set to. */
	float reverb_values[22];
	UINT32 random;
};

/* The calls of the first engines lack some of those of the last. */
const void *calls_of_cue(BOOL second);
const void *calls_of_sound_bank(BOOL first);
const void *calls_of_wave_bank(BOOL first);
extern const struct xact_wave_face_calls wave_calls;

UINT32 now_in_ms(void);
/* From zero up to one, which is left out. */
float any_number(xact_engine *engine);
/* A notice for the program: at once, from the call that caused it, or from the thread that moves the engine on. */
void tell(xact_engine *engine, xact_notice *notice);
void tell_later(xact_engine *engine, const xact_notice *notice);
void tell_cue(xact_cue *cue, BYTE type, DWORD marker);
void tell_wave(xact_wave *wave, BYTE type);
/* The volume of a category in those above it. */
float category_volume(const settings *from, UINT32 index);
BOOL category_within(const settings *from, UINT32 index, UINT32 outer);

HRESULT WINAPI raven_xact_class_object(REFCLSID clsid, REFIID iid, void **out);

#endif
