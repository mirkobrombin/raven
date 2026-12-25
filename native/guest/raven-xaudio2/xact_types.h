/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* What a program of XACT sees: the calls of its objects in their order, the records it hands over and gets back, and the numbers of its errors, states and notices. The
 * programs that test the library are built with it as well. */
#ifndef RAVEN_XACT_TYPES_H
#define RAVEN_XACT_TYPES_H

#include <windows.h>
#include <mmreg.h>

#define XACT_ERROR(number) ((HRESULT)(0x8ac70000u | (number)))
#define XACT_ALREADY_INITIALIZED XACT_ERROR(1)
#define XACT_NOT_INITIALIZED XACT_ERROR(2)
#define XACT_NO_CALLBACK XACT_ERROR(4)
#define XACT_INVALID_USAGE XACT_ERROR(6)
#define XACT_INVALID_DATA XACT_ERROR(7)
#define XACT_INSTANCE_LIMIT XACT_ERROR(8)
#define XACT_NO_SETTINGS XACT_ERROR(9)
#define XACT_INVALID_VARIABLE XACT_ERROR(10)
#define XACT_INVALID_CATEGORY XACT_ERROR(11)
#define XACT_INVALID_CUE XACT_ERROR(12)
#define XACT_INVALID_WAVE XACT_ERROR(13)
#define XACT_READ_FAILED XACT_ERROR(16)
#define XACT_NO_WAVE_BANK XACT_ERROR(19)
#define XACT_PAST_THE_END XACT_ERROR(25)

#define XACT_NONE 0xffff
#define XACT_FOREVER 0xff
#define XACT_NAME 255

enum { XACT_STOP_IMMEDIATE = 1, XACT_MANAGE_DATA = 1, XACT_BACKGROUND_MUSIC = 2, XACT_UNITS_MS = 4, XACT_UNITS_SAMPLES = 8 };
enum { XACT_CREATED = 1, XACT_PREPARING = 2, XACT_PREPARED = 4, XACT_PLAYING = 8, XACT_STOPPING = 0x10, XACT_STOPPED = 0x20, XACT_PAUSED = 0x40, XACT_IN_USE = 0x80 };

enum {
	NOTICE_CUE_PREPARED = 1,
	NOTICE_CUE_PLAY,
	NOTICE_CUE_STOP,
	NOTICE_CUE_DESTROYED,
	NOTICE_MARKER,
	NOTICE_SOUND_BANK_DESTROYED,
	NOTICE_WAVE_BANK_DESTROYED,
	NOTICE_LOCAL_VARIABLE,
	NOTICE_GLOBAL_VARIABLE,
	NOTICE_WAVE_PREPARED = 12,
	NOTICE_WAVE_PLAY,
	NOTICE_WAVE_STOP,
	NOTICE_WAVE_LOOPED,
	NOTICE_WAVE_DESTROYED,
	NOTICE_WAVE_BANK_PREPARED,
	NOTICE_WAVE_BANK_INVALID,
	NOTICE_PERSISTS = 1,
};

/* ---- wave banks ---- */

enum { BANK_DATA, BANK_ENTRIES, BANK_SEEK_TABLES, BANK_NAMES, BANK_WAVES, BANK_SEGMENTS };
enum { BANK_STREAMING = 1, BANK_HAS_NAMES = 0x10000, BANK_COMPACT = 0x20000, BANK_HAS_SEEK_TABLES = 0x80000 };
enum { WAVE_PCM, WAVE_XMA, WAVE_ADPCM, WAVE_WMA };
#define WAVE_BANK_MAGIC 0x444e4257
#define WAVE_NAME 64

#pragma pack(push, 1)
typedef struct xact_region {
	DWORD offset, length;
} xact_region;

/* Two bits of the kind, three of channels, eighteen of the rate, eight of the block and one of sixteen bits. */
typedef DWORD xact_wave_format;
#define FORMAT_KIND(format) ((format) & 3)
#define FORMAT_CHANNELS(format) ((format) >> 2 & 7)
#define FORMAT_RATE(format) ((format) >> 5 & 0x3ffff)
#define FORMAT_BLOCK(format) ((format) >> 23 & 0xff)
#define FORMAT_WIDE(format) ((format) >> 31)
#define MAKE_FORMAT(kind, channels, rate, block, wide) ((DWORD)(kind) | (DWORD)(channels) << 2 | (DWORD)(rate) << 5 | (DWORD)(block) << 23 | (DWORD)(wide) << 31)

typedef struct xact_bank_header {
	DWORD magic, version, header_version;
	xact_region segments[BANK_SEGMENTS];
} xact_bank_header;

typedef struct xact_bank_data {
	DWORD flags, count;
	char name[WAVE_NAME];
	DWORD entry_size, name_size, alignment;
	xact_wave_format format;
	FILETIME built;
} xact_bank_data;

typedef struct xact_entry {
	/* Four bits of flags, then the length in samples. */
	DWORD duration;
	xact_wave_format format;
	xact_region play;
	/* The first sample of the loop and its length. */
	xact_region loop;
} xact_entry;
#pragma pack(pop)

/* ---- records ---- */

typedef struct xact_engine_face xact_engine_face;
typedef struct xact_sound_bank_face xact_sound_bank_face;
typedef struct xact_wave_bank_face xact_wave_bank_face;
typedef struct xact_cue_face xact_cue_face;
typedef struct xact_wave_face xact_wave_face;

typedef struct xact_renderer {
	WCHAR id[XACT_NAME], name[XACT_NAME];
	BOOL is_default;
} xact_renderer;

typedef BOOL (WINAPI *xact_read_file)(HANDLE file, void *data, DWORD size, DWORD *done, OVERLAPPED *state);
typedef BOOL (WINAPI *xact_read_result)(HANDLE file, OVERLAPPED *state, DWORD *done, BOOL wait);

typedef struct xact_streaming {
	HANDLE file;
	DWORD offset, flags;
	WORD packet;
} xact_streaming;

typedef struct xact_cue_properties {
	char name[XACT_NAME];
	BOOL interactive;
	WORD variable, variations;
	BYTE limit, instances;
} xact_cue_properties;

typedef struct xact_track_properties {
	LONG duration;
	WORD variations;
	BYTE channels;
	WORD variation;
	BYTE loops;
} xact_track_properties;

typedef struct xact_cue_instance_properties {
	DWORD attributes;
	xact_cue_properties cue;
	struct {
		WORD index;
		BYTE weight;
		float low, high;
		BOOL linger;
	} variation;
	struct {
		WORD category;
		BYTE priority;
		SHORT pitch;
		float volume;
		WORD count;
		xact_track_properties tracks[1];
	} sound;
} xact_cue_instance_properties;

typedef struct xact_wave_properties {
	char name[WAVE_NAME];
	xact_wave_format format;
	DWORD duration;
	xact_region loop;
	BOOL streaming;
} xact_wave_properties;

typedef struct xact_wave_instance_properties {
	xact_wave_properties wave;
	BOOL background;
} xact_wave_instance_properties;

#pragma pack(push, 1)
typedef struct xact_wanted_notice {
	BYTE type, flags;
	xact_sound_bank_face *sound_bank;
	xact_wave_bank_face *wave_bank;
	xact_cue_face *cue;
	xact_wave_face *wave;
	WORD cue_index, wave_index;
	void *context;
} xact_wanted_notice;

typedef struct xact_notice {
	BYTE type;
	LONG time;
	void *context;
	union {
		struct {
			WORD index;
			xact_sound_bank_face *bank;
			xact_cue_face *cue;
			DWORD marker;
		} cue;
		xact_sound_bank_face *sound_bank;
		xact_wave_bank_face *wave_bank;
		struct {
			WORD cue_index;
			xact_sound_bank_face *bank;
			xact_cue_face *cue;
			WORD index;
			float value;
			BOOL local;
		} variable;
		struct {
			xact_wave_bank_face *bank;
			WORD index, cue_index;
			xact_sound_bank_face *sound_bank;
			xact_cue_face *cue;
			xact_wave_face *wave;
		} wave;
	};
} xact_notice;
#pragma pack(pop)

typedef void (WINAPI *xact_notice_callback)(const xact_notice *notice);

typedef struct xact_parameters {
	DWORD look_ahead;
	void *settings;
	DWORD settings_size, settings_flags, settings_attributes;
	xact_read_file read_file;
	xact_read_result read_result;
	xact_notice_callback callback;
	const WCHAR *renderer;
	/* Only the engines of the third version have these two. */
	void *audio, *mastering;
} xact_parameters;

/* ---- the calls ---- */

#define CALLS(name) struct name { const struct name##_calls *calls; }; struct name##_calls

CALLS(xact_cue_face) {
	HRESULT (WINAPI *play)(xact_cue_face *self);
	HRESULT (WINAPI *stop)(xact_cue_face *self, DWORD flags);
	HRESULT (WINAPI *get_state)(xact_cue_face *self, DWORD *state);
	HRESULT (WINAPI *destroy)(xact_cue_face *self);
	HRESULT (WINAPI *set_matrix)(xact_cue_face *self, UINT32 from, UINT32 to, const float *matrix);
	WORD (WINAPI *variable_index)(xact_cue_face *self, const char *name);
	HRESULT (WINAPI *set_variable)(xact_cue_face *self, WORD index, float value);
	HRESULT (WINAPI *get_variable)(xact_cue_face *self, WORD index, float *value);
	HRESULT (WINAPI *pause)(xact_cue_face *self, BOOL pause);
	HRESULT (WINAPI *properties)(xact_cue_face *self, xact_cue_instance_properties **out);
	HRESULT (WINAPI *set_outputs)(xact_cue_face *self, const void *sends);
	HRESULT (WINAPI *set_output_matrix)(xact_cue_face *self, void *voice, UINT32 from, UINT32 to, const float *matrix);
};

CALLS(xact_wave_face) {
	HRESULT (WINAPI *destroy)(xact_wave_face *self);
	HRESULT (WINAPI *play)(xact_wave_face *self);
	HRESULT (WINAPI *stop)(xact_wave_face *self, DWORD flags);
	HRESULT (WINAPI *pause)(xact_wave_face *self, BOOL pause);
	HRESULT (WINAPI *get_state)(xact_wave_face *self, DWORD *state);
	HRESULT (WINAPI *set_pitch)(xact_wave_face *self, SHORT pitch);
	HRESULT (WINAPI *set_volume)(xact_wave_face *self, float volume);
	HRESULT (WINAPI *set_matrix)(xact_wave_face *self, UINT32 from, UINT32 to, const float *matrix);
	HRESULT (WINAPI *properties)(xact_wave_face *self, xact_wave_instance_properties *out);
};

CALLS(xact_sound_bank_face) {
	WORD (WINAPI *cue_index)(xact_sound_bank_face *self, const char *name);
	HRESULT (WINAPI *cue_count)(xact_sound_bank_face *self, WORD *count);
	HRESULT (WINAPI *cue_properties)(xact_sound_bank_face *self, WORD index, xact_cue_properties *out);
	HRESULT (WINAPI *prepare)(xact_sound_bank_face *self, WORD index, DWORD flags, LONG offset, xact_cue_face **out);
	HRESULT (WINAPI *play)(xact_sound_bank_face *self, WORD index, DWORD flags, LONG offset, xact_cue_face **out);
	HRESULT (WINAPI *stop)(xact_sound_bank_face *self, WORD index, DWORD flags);
	HRESULT (WINAPI *destroy)(xact_sound_bank_face *self);
	HRESULT (WINAPI *get_state)(xact_sound_bank_face *self, DWORD *state);
};

CALLS(xact_wave_bank_face) {
	HRESULT (WINAPI *destroy)(xact_wave_bank_face *self);
	HRESULT (WINAPI *wave_count)(xact_wave_bank_face *self, WORD *count);
	WORD (WINAPI *wave_index)(xact_wave_bank_face *self, const char *name);
	HRESULT (WINAPI *wave_properties)(xact_wave_bank_face *self, WORD index, xact_wave_properties *out);
	HRESULT (WINAPI *prepare)(xact_wave_bank_face *self, WORD index, DWORD flags, DWORD offset, BYTE loops, xact_wave_face **out);
	HRESULT (WINAPI *play)(xact_wave_bank_face *self, WORD index, DWORD flags, DWORD offset, BYTE loops, xact_wave_face **out);
	HRESULT (WINAPI *stop)(xact_wave_bank_face *self, WORD index, DWORD flags);
	HRESULT (WINAPI *get_state)(xact_wave_bank_face *self, DWORD *state);
};

CALLS(xact_engine_face) {
	HRESULT (WINAPI *query)(xact_engine_face *self, REFIID iid, void **out);
	ULONG (WINAPI *reference)(xact_engine_face *self);
	ULONG (WINAPI *release)(xact_engine_face *self);
	HRESULT (WINAPI *renderer_count)(xact_engine_face *self, WORD *count);
	HRESULT (WINAPI *renderer_details)(xact_engine_face *self, WORD index, xact_renderer *out);
	HRESULT (WINAPI *mix_format)(xact_engine_face *self, WAVEFORMATEXTENSIBLE *out);
	HRESULT (WINAPI *initialize)(xact_engine_face *self, const xact_parameters *parameters);
	HRESULT (WINAPI *shut_down)(xact_engine_face *self);
	HRESULT (WINAPI *do_work)(xact_engine_face *self);
	HRESULT (WINAPI *sound_bank)(xact_engine_face *self, const void *data, DWORD size, DWORD flags, DWORD attributes, xact_sound_bank_face **out);
	HRESULT (WINAPI *memory_wave_bank)(xact_engine_face *self, const void *data, DWORD size, DWORD flags, DWORD attributes, xact_wave_bank_face **out);
	HRESULT (WINAPI *streaming_wave_bank)(xact_engine_face *self, const xact_streaming *parameters, xact_wave_bank_face **out);
	HRESULT (WINAPI *wave_of_file)(xact_engine_face *self, DWORD flags, const char *path, WORD packet, DWORD alignment, DWORD offset, BYTE loops, xact_wave_face **out);
	HRESULT (WINAPI *wave_of_memory)(xact_engine_face *self, DWORD flags, xact_entry entry, DWORD *seek_table, BYTE *data, DWORD offset, BYTE loops, xact_wave_face **out);
	HRESULT (WINAPI *wave_of_stream)(xact_engine_face *self, DWORD flags, xact_entry entry, xact_streaming parameters, DWORD alignment, DWORD *seek_table, DWORD offset, BYTE loops, xact_wave_face **out);
	HRESULT (WINAPI *want_notice)(xact_engine_face *self, const xact_wanted_notice *notice);
	HRESULT (WINAPI *unwant_notice)(xact_engine_face *self, const xact_wanted_notice *notice);
	WORD (WINAPI *category)(xact_engine_face *self, const char *name);
	HRESULT (WINAPI *stop)(xact_engine_face *self, WORD category, DWORD flags);
	HRESULT (WINAPI *set_volume)(xact_engine_face *self, WORD category, float volume);
	HRESULT (WINAPI *pause)(xact_engine_face *self, WORD category, BOOL pause);
	WORD (WINAPI *variable_index)(xact_engine_face *self, const char *name);
	HRESULT (WINAPI *set_variable)(xact_engine_face *self, WORD index, float value);
	HRESULT (WINAPI *get_variable)(xact_engine_face *self, WORD index, float *value);
};
#undef CALLS

#endif
