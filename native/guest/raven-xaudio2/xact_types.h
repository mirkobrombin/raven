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
