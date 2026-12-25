/* SPDX-License-Identifier: MIT
 *
 * The MCI's commands as strings: a command, a device and words that each stand for a flag, a number or a name. The words are turned
 * into the structures of the commands as numbers, and what those answer back into text.
 */
#include "mci.h"
#include <digitalv.h>

#define MAX_WORDS 64

/* What the word of a command brings with it. */
enum kind {
	KIND_FLAG,
	/* A time or number that follows, which goes to the place named. */
	KIND_FROM,
	KIND_TO,
	KIND_TRACK,
	KIND_NUMBER,
	/* The item asked for, or the time format to set, is the value beside the word. */
	KIND_ITEM,
	KIND_FORMAT,
	KIND_AUDIO,
	/* A name that follows. */
	KIND_TYPE,
	KIND_ALIAS,
	/* A number that follows and that nothing here has a use for. */
	KIND_PASSED,
	/* For films: four numbers, a window or `default`, a text, how a window is shown, a style, and a number for a place in `film_words`. */
	KIND_RECT,
	KIND_WINDOW,
	KIND_TEXT,
	KIND_STATE,
	KIND_STYLE,
	KIND_VALUE,
};

/* The numbers the words of films bring. */
enum { WORD_VALUE, WORD_FRAMES, WORD_AT, WORD_EVERY, WORD_USER, WORD_COUNT };

typedef struct keyword {
	UINT message;
	const WCHAR *text;
	DWORD flag;
	enum kind kind;
	/* The value of an item or a format, or where in MCI_WAVE_SET_PARMS a number goes. */
	DWORD value;
} keyword;

/* What "avivideo" has for the whole screen and for a window of its own; the public headers leave it out. */
#define PLAY_WINDOW 0x01000000
#define PLAY_WHOLE_SCREEN 0x02000000

#define SET_AT(field) offsetof(MCI_WAVE_SET_PARMS, field)

/* Of the words that begin alike the longest comes first. */
static const keyword keywords[] = {
	{0, L"wait", MCI_WAIT, KIND_FLAG},
	{0, L"notify", MCI_NOTIFY, KIND_FLAG},
	{MCI_OPEN, L"type", MCI_OPEN_TYPE, KIND_TYPE},
	{MCI_OPEN, L"alias", MCI_OPEN_ALIAS, KIND_ALIAS},
	{MCI_OPEN, L"shareable", MCI_OPEN_SHAREABLE, KIND_FLAG},
	{MCI_OPEN, L"buffer", 0, KIND_PASSED},
	{MCI_OPEN, L"parent", MCI_DGV_OPEN_PARENT, KIND_WINDOW},
	{MCI_OPEN, L"style child", MCI_DGV_OPEN_WS, KIND_STATE, WS_CHILD},
	{MCI_OPEN, L"style popup", MCI_DGV_OPEN_WS, KIND_STATE, WS_POPUP},
	{MCI_OPEN, L"style overlapped", MCI_DGV_OPEN_WS, KIND_STATE, WS_OVERLAPPEDWINDOW},
	{MCI_OPEN, L"style", MCI_DGV_OPEN_WS, KIND_STYLE},
	{MCI_BREAK, L"on", 0, KIND_PASSED},
	{MCI_BREAK, L"off", 0, KIND_FLAG},
	{MCI_PLAY, L"from", MCI_FROM, KIND_FROM},
	{MCI_PLAY, L"to", MCI_TO, KIND_TO},
	{MCI_RECORD, L"from", MCI_FROM, KIND_FROM},
	{MCI_RECORD, L"to", MCI_TO, KIND_TO},
	{MCI_RECORD, L"insert", MCI_RECORD_INSERT, KIND_FLAG},
	{MCI_RECORD, L"overwrite", MCI_RECORD_OVERWRITE, KIND_FLAG},
	{MCI_SEEK, L"to start", MCI_SEEK_TO_START, KIND_FLAG},
	{MCI_SEEK, L"to end", MCI_SEEK_TO_END, KIND_FLAG},
	{MCI_SEEK, L"to", MCI_TO, KIND_TO},
	{MCI_CUE, L"input", MCI_WAVE_INPUT, KIND_FLAG},
	{MCI_CUE, L"output", MCI_WAVE_OUTPUT, KIND_FLAG},
	{MCI_INFO, L"file", MCI_INFO_FILE, KIND_FLAG},
	{MCI_INFO, L"product", MCI_INFO_PRODUCT, KIND_FLAG},
	{MCI_INFO, L"name", MCI_INFO_NAME, KIND_FLAG},
	{MCI_INFO, L"copyright", MCI_INFO_COPYRIGHT, KIND_FLAG},
	{MCI_SYSINFO, L"quantity", MCI_SYSINFO_QUANTITY, KIND_FLAG},
	{MCI_SYSINFO, L"open", MCI_SYSINFO_OPEN, KIND_FLAG},
	{MCI_SYSINFO, L"installname", MCI_SYSINFO_INSTALLNAME, KIND_FLAG},
	{MCI_SYSINFO, L"name", MCI_SYSINFO_NAME, KIND_TRACK},
	{MCI_STATUS, L"start position", MCI_STATUS_ITEM | MCI_STATUS_START, KIND_ITEM, MCI_STATUS_POSITION},
	{MCI_STATUS, L"position", MCI_STATUS_ITEM, KIND_ITEM, MCI_STATUS_POSITION},
	{MCI_STATUS, L"length", MCI_STATUS_ITEM, KIND_ITEM, MCI_STATUS_LENGTH},
	{MCI_STATUS, L"number of tracks", MCI_STATUS_ITEM, KIND_ITEM, MCI_STATUS_NUMBER_OF_TRACKS},
	{MCI_STATUS, L"current track", MCI_STATUS_ITEM, KIND_ITEM, MCI_STATUS_CURRENT_TRACK},
	{MCI_STATUS, L"mode", MCI_STATUS_ITEM, KIND_ITEM, MCI_STATUS_MODE},
	{MCI_STATUS, L"media present", MCI_STATUS_ITEM, KIND_ITEM, MCI_STATUS_MEDIA_PRESENT},
	{MCI_STATUS, L"ready", MCI_STATUS_ITEM, KIND_ITEM, MCI_STATUS_READY},
	{MCI_STATUS, L"time format", MCI_STATUS_ITEM, KIND_ITEM, MCI_STATUS_TIME_FORMAT},
	{MCI_STATUS, L"track", MCI_TRACK, KIND_TRACK},
	{MCI_STATUS, L"format tag", MCI_STATUS_ITEM, KIND_ITEM, MCI_WAVE_STATUS_FORMATTAG},
	{MCI_STATUS, L"channels", MCI_STATUS_ITEM, KIND_ITEM, MCI_WAVE_STATUS_CHANNELS},
	{MCI_STATUS, L"samplespersec", MCI_STATUS_ITEM, KIND_ITEM, MCI_WAVE_STATUS_SAMPLESPERSEC},
	{MCI_STATUS, L"bytespersec", MCI_STATUS_ITEM, KIND_ITEM, MCI_WAVE_STATUS_AVGBYTESPERSEC},
	{MCI_STATUS, L"alignment", MCI_STATUS_ITEM, KIND_ITEM, MCI_WAVE_STATUS_BLOCKALIGN},
	{MCI_STATUS, L"bitspersample", MCI_STATUS_ITEM, KIND_ITEM, MCI_WAVE_STATUS_BITSPERSAMPLE},
	{MCI_STATUS, L"level", MCI_STATUS_ITEM, KIND_ITEM, MCI_WAVE_STATUS_LEVEL},
	{MCI_STATUS, L"tempo", MCI_STATUS_ITEM, KIND_ITEM, MCI_SEQ_STATUS_TEMPO},
	{MCI_STATUS, L"port", MCI_STATUS_ITEM, KIND_ITEM, MCI_SEQ_STATUS_PORT},
	{MCI_STATUS, L"slave", MCI_STATUS_ITEM, KIND_ITEM, MCI_SEQ_STATUS_SLAVE},
	{MCI_STATUS, L"master", MCI_STATUS_ITEM, KIND_ITEM, MCI_SEQ_STATUS_MASTER},
	{MCI_STATUS, L"offset", MCI_STATUS_ITEM, KIND_ITEM, MCI_SEQ_STATUS_OFFSET},
	{MCI_STATUS, L"division type", MCI_STATUS_ITEM, KIND_ITEM, MCI_SEQ_STATUS_DIVTYPE},
	{MCI_GETDEVCAPS, L"can record", MCI_GETDEVCAPS_ITEM, KIND_ITEM, MCI_GETDEVCAPS_CAN_RECORD},
	{MCI_GETDEVCAPS, L"can save", MCI_GETDEVCAPS_ITEM, KIND_ITEM, MCI_GETDEVCAPS_CAN_SAVE},
	{MCI_GETDEVCAPS, L"can play", MCI_GETDEVCAPS_ITEM, KIND_ITEM, MCI_GETDEVCAPS_CAN_PLAY},
	{MCI_GETDEVCAPS, L"can eject", MCI_GETDEVCAPS_ITEM, KIND_ITEM, MCI_GETDEVCAPS_CAN_EJECT},
	{MCI_GETDEVCAPS, L"has audio", MCI_GETDEVCAPS_ITEM, KIND_ITEM, MCI_GETDEVCAPS_HAS_AUDIO},
	{MCI_GETDEVCAPS, L"has video", MCI_GETDEVCAPS_ITEM, KIND_ITEM, MCI_GETDEVCAPS_HAS_VIDEO},
	{MCI_GETDEVCAPS, L"uses files", MCI_GETDEVCAPS_ITEM, KIND_ITEM, MCI_GETDEVCAPS_USES_FILES},
	{MCI_GETDEVCAPS, L"compound device", MCI_GETDEVCAPS_ITEM, KIND_ITEM, MCI_GETDEVCAPS_COMPOUND_DEVICE},
	{MCI_GETDEVCAPS, L"device type", MCI_GETDEVCAPS_ITEM, KIND_ITEM, MCI_GETDEVCAPS_DEVICE_TYPE},
	{MCI_GETDEVCAPS, L"inputs", MCI_GETDEVCAPS_ITEM, KIND_ITEM, MCI_WAVE_GETDEVCAPS_INPUTS},
	{MCI_GETDEVCAPS, L"outputs", MCI_GETDEVCAPS_ITEM, KIND_ITEM, MCI_WAVE_GETDEVCAPS_OUTPUTS},
	{MCI_SET, L"time format milliseconds", MCI_SET_TIME_FORMAT, KIND_FORMAT, MCI_FORMAT_MILLISECONDS},
	{MCI_SET, L"time format ms", MCI_SET_TIME_FORMAT, KIND_FORMAT, MCI_FORMAT_MILLISECONDS},
	{MCI_SET, L"time format hms", MCI_SET_TIME_FORMAT, KIND_FORMAT, MCI_FORMAT_HMS},
	{MCI_SET, L"time format msf", MCI_SET_TIME_FORMAT, KIND_FORMAT, MCI_FORMAT_MSF},
	{MCI_SET, L"time format tmsf", MCI_SET_TIME_FORMAT, KIND_FORMAT, MCI_FORMAT_TMSF},
	{MCI_SET, L"time format frames", MCI_SET_TIME_FORMAT, KIND_FORMAT, MCI_FORMAT_FRAMES},
	{MCI_SET, L"time format bytes", MCI_SET_TIME_FORMAT, KIND_FORMAT, MCI_FORMAT_BYTES},
	{MCI_SET, L"time format samples", MCI_SET_TIME_FORMAT, KIND_FORMAT, MCI_FORMAT_SAMPLES},
	{MCI_SET, L"time format song pointer", MCI_SET_TIME_FORMAT, KIND_FORMAT, MCI_SEQ_FORMAT_SONGPTR},
	{MCI_SET, L"time format smpte 30 drop", MCI_SET_TIME_FORMAT, KIND_FORMAT, MCI_FORMAT_SMPTE_30DROP},
	{MCI_SET, L"time format smpte 30", MCI_SET_TIME_FORMAT, KIND_FORMAT, MCI_FORMAT_SMPTE_30},
	{MCI_SET, L"time format smpte 25", MCI_SET_TIME_FORMAT, KIND_FORMAT, MCI_FORMAT_SMPTE_25},
	{MCI_SET, L"time format smpte 24", MCI_SET_TIME_FORMAT, KIND_FORMAT, MCI_FORMAT_SMPTE_24},
	{MCI_SET, L"audio all", MCI_SET_AUDIO, KIND_AUDIO, MCI_SET_AUDIO_ALL},
	{MCI_SET, L"audio left", MCI_SET_AUDIO, KIND_AUDIO, MCI_SET_AUDIO_LEFT},
	{MCI_SET, L"audio right", MCI_SET_AUDIO, KIND_AUDIO, MCI_SET_AUDIO_RIGHT},
	{MCI_SET, L"video", MCI_SET_VIDEO, KIND_FLAG},
	{MCI_SET, L"on", MCI_SET_ON, KIND_FLAG},
	{MCI_SET, L"off", MCI_SET_OFF, KIND_FLAG},
	{MCI_SET, L"door open", MCI_SET_DOOR_OPEN, KIND_FLAG},
	{MCI_SET, L"door closed", MCI_SET_DOOR_CLOSED, KIND_FLAG},
	{MCI_SET, L"format tag", MCI_WAVE_SET_FORMATTAG, KIND_NUMBER, SET_AT(wFormatTag)},
	{MCI_SET, L"channels", MCI_WAVE_SET_CHANNELS, KIND_NUMBER, SET_AT(nChannels)},
	{MCI_SET, L"samplespersec", MCI_WAVE_SET_SAMPLESPERSEC, KIND_NUMBER, SET_AT(nSamplesPerSec)},
	{MCI_SET, L"bytespersec", MCI_WAVE_SET_AVGBYTESPERSEC, KIND_NUMBER, SET_AT(nAvgBytesPerSec)},
	{MCI_SET, L"alignment", MCI_WAVE_SET_BLOCKALIGN, KIND_NUMBER, SET_AT(nBlockAlign)},
	{MCI_SET, L"bitspersample", MCI_WAVE_SET_BITSPERSAMPLE, KIND_NUMBER, SET_AT(wBitsPerSample)},
	{MCI_SET, L"any input", MCI_WAVE_SET_ANYINPUT, KIND_FLAG},
	{MCI_SET, L"any output", MCI_WAVE_SET_ANYOUTPUT, KIND_FLAG},
	{MCI_SET, L"tempo", MCI_SEQ_SET_TEMPO, KIND_NUMBER, offsetof(MCI_SEQ_SET_PARMS, dwTempo)},
	/* The synthesizer is what the mapper stands for, and a song starts by its own clock. */
	{MCI_SET, L"port mapper", 0, KIND_FLAG},
	{MCI_SET, L"port", 0, KIND_PASSED},
	{MCI_SET, L"slave file", 0, KIND_FLAG},
	{MCI_SET, L"slave none", 0, KIND_FLAG},
	{MCI_SET, L"master none", 0, KIND_FLAG},
	{MCI_SET, L"offset", 0, KIND_PASSED},
	{MCI_SET, L"input", 0, KIND_PASSED},
	{MCI_SET, L"output", 0, KIND_PASSED},
	{MCI_SAVE, L"", MCI_SAVE_FILE, KIND_ALIAS},
};

static const struct { const WCHAR *text; UINT message; } commands[] = {
	{L"open", MCI_OPEN}, {L"close", MCI_CLOSE}, {L"play", MCI_PLAY}, {L"stop", MCI_STOP}, {L"pause", MCI_PAUSE}, {L"resume", MCI_RESUME},
	{L"seek", MCI_SEEK}, {L"status", MCI_STATUS}, {L"set", MCI_SET}, {L"info", MCI_INFO}, {L"capability", MCI_GETDEVCAPS},
	{L"sysinfo", MCI_SYSINFO}, {L"record", MCI_RECORD}, {L"save", MCI_SAVE}, {L"cue", MCI_CUE}, {L"break", MCI_BREAK}, {L"load", MCI_LOAD},
};

#define ITEM(text, flags, value) {MCI_STATUS, text, MCI_STATUS_ITEM | (flags), KIND_ITEM, value}
#define ABLE(text, value) {MCI_GETDEVCAPS, text, MCI_GETDEVCAPS_ITEM, KIND_ITEM, value}

/* The words of films, which have no others but those of every type. */
static const keyword film_keywords[] = {
	{0, L"wait", MCI_WAIT, KIND_FLAG},
	{0, L"notify", MCI_NOTIFY, KIND_FLAG},
	{MCI_PLAY, L"from", MCI_FROM, KIND_FROM},
	{MCI_PLAY, L"to", MCI_TO, KIND_TO},
	{MCI_PLAY, L"repeat", MCI_DGV_PLAY_REPEAT, KIND_FLAG},
	{MCI_PLAY, L"reverse", MCI_DGV_PLAY_REVERSE, KIND_FLAG},
	{MCI_PLAY, L"fullscreen", PLAY_WHOLE_SCREEN, KIND_FLAG},
	{MCI_PLAY, L"window", PLAY_WINDOW, KIND_FLAG},
	{MCI_SEEK, L"to start", MCI_SEEK_TO_START, KIND_FLAG},
	{MCI_SEEK, L"to end", MCI_SEEK_TO_END, KIND_FLAG},
	{MCI_SEEK, L"to", MCI_TO, KIND_TO},
	{MCI_STEP, L"by", MCI_DGV_STEP_FRAMES, KIND_VALUE, WORD_FRAMES},
	{MCI_STEP, L"reverse", MCI_DGV_STEP_REVERSE, KIND_FLAG},
	{MCI_STOP, L"hold", MCI_DGV_STOP_HOLD, KIND_FLAG},
	{MCI_CUE, L"input", MCI_DGV_CUE_INPUT, KIND_FLAG},
	{MCI_CUE, L"output", MCI_DGV_CUE_OUTPUT, KIND_FLAG},
	{MCI_CUE, L"noshow", MCI_DGV_CUE_NOSHOW, KIND_FLAG},
	{MCI_CUE, L"to", MCI_TO, KIND_TO},
	{MCI_BREAK, L"on", 0, KIND_PASSED},
	{MCI_BREAK, L"off", 0, KIND_FLAG},
	{MCI_REALIZE, L"normal", MCI_DGV_REALIZE_NORM, KIND_FLAG},
	{MCI_REALIZE, L"background", MCI_DGV_REALIZE_BKGD, KIND_FLAG},
	{MCI_UPDATE, L"hdc", MCI_DGV_UPDATE_HDC, KIND_WINDOW},
	{MCI_UPDATE, L"at", MCI_DGV_RECT, KIND_RECT},
	{MCI_UPDATE, L"paint", MCI_DGV_UPDATE_PAINT, KIND_FLAG},
	{MCI_SIGNAL, L"at", MCI_DGV_SIGNAL_AT, KIND_VALUE, WORD_AT},
	{MCI_SIGNAL, L"every", MCI_DGV_SIGNAL_EVERY, KIND_VALUE, WORD_EVERY},
	{MCI_SIGNAL, L"uservalue", MCI_DGV_SIGNAL_USERVAL, KIND_VALUE, WORD_USER},
	{MCI_SIGNAL, L"cancel", MCI_DGV_SIGNAL_CANCEL, KIND_FLAG},
	{MCI_SIGNAL, L"return position", MCI_DGV_SIGNAL_POSITION, KIND_FLAG},
	{MCI_INFO, L"file", MCI_INFO_FILE, KIND_FLAG},
	{MCI_INFO, L"product", MCI_INFO_PRODUCT, KIND_FLAG},
	{MCI_INFO, L"version", MCI_INFO_VERSION, KIND_FLAG},
	{MCI_INFO, L"window text", MCI_DGV_INFO_TEXT, KIND_FLAG},
	{MCI_INFO, L"usage", MCI_DGV_INFO_ITEM, KIND_ITEM, MCI_DGV_INFO_USAGE},
	{MCI_INFO, L"audio quality", MCI_DGV_INFO_ITEM, KIND_ITEM, MCI_DGV_INFO_AUDIO_QUALITY},
	{MCI_INFO, L"video quality", MCI_DGV_INFO_ITEM, KIND_ITEM, MCI_DGV_INFO_VIDEO_QUALITY},
	ITEM(L"start position", MCI_STATUS_START, MCI_STATUS_POSITION),
	ITEM(L"position", 0, MCI_STATUS_POSITION),
	ITEM(L"length", 0, MCI_STATUS_LENGTH),
	ITEM(L"number of tracks", 0, MCI_STATUS_NUMBER_OF_TRACKS),
	ITEM(L"current track", 0, MCI_STATUS_CURRENT_TRACK),
	ITEM(L"mode", 0, MCI_STATUS_MODE),
	ITEM(L"media present", 0, MCI_STATUS_MEDIA_PRESENT),
	ITEM(L"ready", 0, MCI_STATUS_READY),
	ITEM(L"time format", 0, MCI_STATUS_TIME_FORMAT),
	{MCI_STATUS, L"track", MCI_TRACK, KIND_TRACK},
	ITEM(L"nominal frame rate", MCI_DGV_STATUS_NOMINAL, MCI_DGV_STATUS_FRAME_RATE),
	ITEM(L"frame rate", 0, MCI_DGV_STATUS_FRAME_RATE),
	ITEM(L"window handle", 0, MCI_DGV_STATUS_HWND),
	ITEM(L"window visible", 0, MCI_DGV_STATUS_WINDOW_VISIBLE),
	ITEM(L"window minimized", 0, MCI_DGV_STATUS_WINDOW_MINIMIZED),
	ITEM(L"window maximized", 0, MCI_DGV_STATUS_WINDOW_MAXIMIZED),
	ITEM(L"speed", 0, MCI_DGV_STATUS_SPEED),
	ITEM(L"audio source", 0, MCI_DGV_STATUS_AUDIO_SOURCE),
	ITEM(L"audio stream", 0, MCI_DGV_STATUS_AUDIO_STREAM),
	ITEM(L"audio", 0, MCI_DGV_STATUS_AUDIO),
	ITEM(L"video stream", 0, MCI_DGV_STATUS_VIDEO_STREAM),
	ITEM(L"video source", 0, MCI_DGV_STATUS_VIDEO_SOURCE),
	ITEM(L"video", 0, MCI_DGV_STATUS_VIDEO),
	ITEM(L"left volume", MCI_DGV_STATUS_LEFT, MCI_DGV_STATUS_VOLUME),
	ITEM(L"right volume", MCI_DGV_STATUS_RIGHT, MCI_DGV_STATUS_VOLUME),
	ITEM(L"volume", 0, MCI_DGV_STATUS_VOLUME),
	ITEM(L"forward", 0, MCI_DGV_STATUS_FORWARD),
	ITEM(L"seek exactly", 0, MCI_DGV_STATUS_SEEK_EXACTLY),
	ITEM(L"bitsperpel", 0, MCI_DGV_STATUS_BITSPERPEL),
	ITEM(L"bitspersample", 0, MCI_DGV_STATUS_BITSPERSAMPLE),
	ITEM(L"brightness", 0, MCI_DGV_STATUS_BRIGHTNESS),
	ITEM(L"color", 0, MCI_DGV_STATUS_COLOR),
	ITEM(L"contrast", 0, MCI_DGV_STATUS_CONTRAST),
	ITEM(L"gamma", 0, MCI_DGV_STATUS_GAMMA),
	ITEM(L"sharpness", 0, MCI_DGV_STATUS_SHARPNESS),
	ITEM(L"tint", 0, MCI_DGV_STATUS_TINT),
	ITEM(L"bass", 0, MCI_DGV_STATUS_BASS),
	ITEM(L"treble", 0, MCI_DGV_STATUS_TREBLE),
	ITEM(L"monitor method", 0, MCI_DGV_STATUS_MONITOR_METHOD),
	ITEM(L"monitor", 0, MCI_DGV_STATUS_MONITOR),
	ITEM(L"file format", 0, MCI_DGV_STATUS_FILEFORMAT),
	ITEM(L"file mode", 0, MCI_DGV_STATUS_FILE_MODE),
	ITEM(L"file completion", 0, MCI_DGV_STATUS_FILE_COMPLETION),
	ITEM(L"pause mode", 0, MCI_DGV_STATUS_PAUSE_MODE),
	ITEM(L"unsaved", 0, MCI_DGV_STATUS_UNSAVED),
	ITEM(L"smpte", 0, MCI_DGV_STATUS_SMPTE),
	ITEM(L"palette handle", 0, MCI_DGV_STATUS_HPAL),
	ABLE(L"can record", MCI_GETDEVCAPS_CAN_RECORD),
	ABLE(L"can save", MCI_GETDEVCAPS_CAN_SAVE),
	ABLE(L"can play", MCI_GETDEVCAPS_CAN_PLAY),
	ABLE(L"can eject", MCI_GETDEVCAPS_CAN_EJECT),
	ABLE(L"can stretch", MCI_DGV_GETDEVCAPS_CAN_STRETCH),
	ABLE(L"can freeze", MCI_DGV_GETDEVCAPS_CAN_FREEZE),
	ABLE(L"can lock", MCI_DGV_GETDEVCAPS_CAN_LOCK),
	ABLE(L"can reverse", MCI_DGV_GETDEVCAPS_CAN_REVERSE),
	ABLE(L"can test", MCI_DGV_GETDEVCAPS_CAN_TEST),
	ABLE(L"has audio", MCI_GETDEVCAPS_HAS_AUDIO),
	ABLE(L"has video", MCI_GETDEVCAPS_HAS_VIDEO),
	ABLE(L"has still", MCI_DGV_GETDEVCAPS_HAS_STILL),
	ABLE(L"uses files", MCI_GETDEVCAPS_USES_FILES),
	ABLE(L"compound device", MCI_GETDEVCAPS_COMPOUND_DEVICE),
	ABLE(L"device type", MCI_GETDEVCAPS_DEVICE_TYPE),
	ABLE(L"windows", MCI_DGV_GETDEVCAPS_MAX_WINDOWS),
	ABLE(L"maximum play rate", MCI_DGV_GETDEVCAPS_MAXIMUM_RATE),
	ABLE(L"minimum play rate", MCI_DGV_GETDEVCAPS_MINIMUM_RATE),
	{MCI_SET, L"time format milliseconds", MCI_SET_TIME_FORMAT, KIND_FORMAT, MCI_FORMAT_MILLISECONDS},
	{MCI_SET, L"time format ms", MCI_SET_TIME_FORMAT, KIND_FORMAT, MCI_FORMAT_MILLISECONDS},
	{MCI_SET, L"time format frames", MCI_SET_TIME_FORMAT, KIND_FORMAT, MCI_FORMAT_FRAMES},
	{MCI_SET, L"audio all", MCI_SET_AUDIO, KIND_AUDIO, MCI_SET_AUDIO_ALL},
	{MCI_SET, L"audio left", MCI_SET_AUDIO, KIND_AUDIO, MCI_SET_AUDIO_LEFT},
	{MCI_SET, L"audio right", MCI_SET_AUDIO, KIND_AUDIO, MCI_SET_AUDIO_RIGHT},
	{MCI_SET, L"audio", MCI_SET_AUDIO, KIND_AUDIO, MCI_SET_AUDIO_ALL},
	{MCI_SET, L"video", MCI_SET_VIDEO, KIND_FLAG},
	{MCI_SET, L"seek exactly", MCI_DGV_SET_SEEK_EXACTLY, KIND_FLAG},
	{MCI_SET, L"speed", MCI_DGV_SET_SPEED, KIND_VALUE, WORD_VALUE},
	{MCI_SET, L"on", MCI_SET_ON, KIND_FLAG},
	{MCI_SET, L"off", MCI_SET_OFF, KIND_FLAG},
	{MCI_SET, L"door open", MCI_SET_DOOR_OPEN, KIND_FLAG},
	{MCI_SET, L"door closed", MCI_SET_DOOR_CLOSED, KIND_FLAG},
	{MCI_SET, L"file format", MCI_DGV_SET_FILEFORMAT, KIND_TEXT},
	{MCI_SET, L"still", MCI_DGV_SET_STILL, KIND_FLAG},
	{MCI_SETAUDIO, L"volume to", MCI_DGV_SETAUDIO_ITEM | MCI_DGV_SETAUDIO_VALUE, KIND_VALUE, WORD_VALUE},
	{MCI_SETAUDIO, L"left", MCI_DGV_SETAUDIO_LEFT, KIND_FLAG},
	{MCI_SETAUDIO, L"right", MCI_DGV_SETAUDIO_RIGHT, KIND_FLAG},
	{MCI_SETAUDIO, L"on", MCI_SET_ON, KIND_FLAG},
	{MCI_SETAUDIO, L"off", MCI_SET_OFF, KIND_FLAG},
	{MCI_SETVIDEO, L"brightness to", MCI_DGV_SETVIDEO_ITEM | MCI_DGV_SETVIDEO_VALUE, KIND_VALUE, WORD_VALUE},
	{MCI_SETVIDEO, L"contrast to", MCI_DGV_SETVIDEO_ITEM | MCI_DGV_SETVIDEO_VALUE, KIND_VALUE, WORD_VALUE},
	{MCI_SETVIDEO, L"color to", MCI_DGV_SETVIDEO_ITEM | MCI_DGV_SETVIDEO_VALUE, KIND_VALUE, WORD_VALUE},
	{MCI_SETVIDEO, L"stream to", MCI_DGV_SETVIDEO_ITEM | MCI_DGV_SETVIDEO_VALUE, KIND_VALUE, WORD_VALUE},
	{MCI_SETVIDEO, L"on", MCI_SET_ON, KIND_FLAG},
	{MCI_SETVIDEO, L"off", MCI_SET_OFF, KIND_FLAG},
	{MCI_WHERE, L"source", MCI_DGV_WHERE_SOURCE, KIND_FLAG},
	{MCI_WHERE, L"destination", MCI_DGV_WHERE_DESTINATION, KIND_FLAG},
	{MCI_WHERE, L"window", MCI_DGV_WHERE_WINDOW, KIND_FLAG},
	{MCI_WHERE, L"frame", MCI_DGV_WHERE_FRAME, KIND_FLAG},
	{MCI_WHERE, L"video", MCI_DGV_WHERE_VIDEO, KIND_FLAG},
	{MCI_WHERE, L"max", MCI_DGV_WHERE_MAX, KIND_FLAG},
	{MCI_PUT, L"source", MCI_DGV_PUT_SOURCE, KIND_FLAG},
	{MCI_PUT, L"destination", MCI_DGV_PUT_DESTINATION, KIND_FLAG},
	{MCI_PUT, L"window client", MCI_DGV_PUT_CLIENT, KIND_FLAG},
	{MCI_PUT, L"window", MCI_DGV_PUT_WINDOW, KIND_FLAG},
	{MCI_PUT, L"frame", MCI_DGV_PUT_FRAME, KIND_FLAG},
	{MCI_PUT, L"video", MCI_DGV_PUT_VIDEO, KIND_FLAG},
	{MCI_PUT, L"at", MCI_DGV_RECT, KIND_RECT},
	{MCI_WINDOW, L"handle", MCI_DGV_WINDOW_HWND, KIND_WINDOW},
	{MCI_WINDOW, L"state hide", MCI_DGV_WINDOW_STATE, KIND_STATE, SW_HIDE},
	{MCI_WINDOW, L"state iconic", MCI_DGV_WINDOW_STATE, KIND_STATE, SW_SHOWMINIMIZED},
	{MCI_WINDOW, L"state show maximized", MCI_DGV_WINDOW_STATE, KIND_STATE, SW_SHOWMAXIMIZED},
	{MCI_WINDOW, L"state maximized", MCI_DGV_WINDOW_STATE, KIND_STATE, SW_SHOWMAXIMIZED},
	{MCI_WINDOW, L"state minimize", MCI_DGV_WINDOW_STATE, KIND_STATE, SW_MINIMIZE},
	{MCI_WINDOW, L"state minimized", MCI_DGV_WINDOW_STATE, KIND_STATE, SW_SHOWMINIMIZED},
	{MCI_WINDOW, L"state no action", MCI_DGV_WINDOW_STATE, KIND_STATE, SW_SHOWNA},
	{MCI_WINDOW, L"state no activate", MCI_DGV_WINDOW_STATE, KIND_STATE, SW_SHOWNOACTIVATE},
	{MCI_WINDOW, L"state normal", MCI_DGV_WINDOW_STATE, KIND_STATE, SW_NORMAL},
	{MCI_WINDOW, L"state restore", MCI_DGV_WINDOW_STATE, KIND_STATE, SW_RESTORE},
	{MCI_WINDOW, L"state show", MCI_DGV_WINDOW_STATE, KIND_STATE, SW_SHOW},
	{MCI_WINDOW, L"text", MCI_DGV_WINDOW_TEXT, KIND_TEXT},
};

/* The words after which a constant comes: one that is not known is a wrong constant, not a wrong word. */
static const struct { UINT message; const WCHAR *text; } constants[] = {{MCI_STATUS, L""}, {MCI_GETDEVCAPS, L""}, {MCI_SET, L"time format"}, {MCI_WINDOW, L"state"}};

static const struct { const WCHAR *text; UINT message; } film_commands[] = {
	{L"where", MCI_WHERE}, {L"put", MCI_PUT}, {L"window", MCI_WINDOW}, {L"update", MCI_UPDATE}, {L"realize", MCI_REALIZE}, {L"step", MCI_STEP},
	{L"setaudio", MCI_SETAUDIO}, {L"setvideo", MCI_SETVIDEO}, {L"signal", MCI_SIGNAL}, {L"configure", MCI_CONFIGURE}, {L"freeze", MCI_FREEZE},
	{L"unfreeze", MCI_UNFREEZE}, {L"copy", MCI_COPY}, {L"cut", MCI_CUT}, {L"paste", MCI_PASTE}, {L"delete", MCI_DELETE}, {L"undo", MCI_UNDO},
	{L"list", MCI_LIST}, {L"monitor", MCI_MONITOR}, {L"capture", MCI_CAPTURE}, {L"quality", MCI_QUALITY}, {L"reserve", MCI_RESERVE}, {L"restore", MCI_RESTORE},
};

/* What no film can do has its words left unread. */
static BOOL unread(UINT message)
{
	switch (message) {
	case MCI_FREEZE: case MCI_UNFREEZE: case MCI_COPY: case MCI_CUT: case MCI_PASTE: case MCI_DELETE: case MCI_UNDO: case MCI_LIST: case MCI_MONITOR:
	case MCI_CAPTURE: case MCI_QUALITY: case MCI_RESERVE: case MCI_RESTORE: case MCI_RECORD: case MCI_SAVE: case MCI_LOAD: case MCI_CONFIGURE:
		return TRUE;
	}
	return FALSE;
}

/* A command string cut into words; a quoted one may hold blanks. */
typedef struct words {
	WCHAR *text;
	const WCHAR *word[MAX_WORDS];
	int count;
} words;

static MCIERROR cut(const WCHAR *command, words *words)
{
	words->count = 0;
	WCHAR *at = words->text = mci_copy(command);
	if (!at)
		return MCIERR_OUT_OF_MEMORY;
	while (*at) {
		while (*at == L' ' || *at == L'\t' || *at == L'\r' || *at == L'\n')
			++at;
		if (!*at)
			break;
		if (words->count == MAX_WORDS)
			return MCIERR_EXTRA_CHARACTERS;
		const WCHAR quote = *at == L'"' ? L'"' : 0;
		words->word[words->count++] = quote ? ++at : at;
		while (*at && (quote ? *at != quote : *at != L' ' && *at != L'\t' && *at != L'\r' && *at != L'\n'))
			++at;
		if (quote && !*at)
			return MCIERR_NO_CLOSING_QUOTE;
		if (*at)
			*at++ = 0;
	}
	return 0;
}

/* How many words from index on the keyword's text matches, 0 for none. */
static int matches(const words *words, int index, const WCHAR *text)
{
	int count = 0;
	while (*text) {
		int length = 0;
		while (text[length] && text[length] != L' ')
			++length;
		if (index + count == words->count || lstrlenW(words->word[index + count]) != length ||
			CompareStringW(LOCALE_INVARIANT, NORM_IGNORECASE, words->word[index + count], length, text, length) != CSTR_EQUAL)
			return 0;
		text += length + (text[length] == L' ');
		++count;
	}
	return count;
}

/* A number, or parts of a time with colons between them: the first part goes to the lowest byte. */
static BOOL number_of(const WCHAR *text, DWORD *value)
{
	DWORD part = 0, whole = 0;
	int parts = 0;
	const BOOL below = *text == L'-';
	if (below)
		++text;
	if (*text < L'0' || *text > L'9')
		return FALSE;
	for (;; ++text) {
		if (*text >= L'0' && *text <= L'9') {
			part = part * 10 + (DWORD)(*text - L'0');
		} else if (*text == L':' && parts < 3) {
			whole |= (part & 0xff) << (8 * parts++);
			part = 0;
		} else if (!*text) {
			break;
		} else {
			return FALSE;
		}
	}
	*value = parts ? whole | (part & 0xff) << (8 * parts) : part;
	if (below)
		*value = 0u - *value;
	return TRUE;
}

typedef struct parsed {
	UINT message;
	DWORD_PTR flags;
	DWORD from, to, track, item;
	const WCHAR *type, *alias;
	MCI_WAVE_SET_PARMS set;
	/* What only films have. */
	BOOL film;
	DWORD words[WORD_COUNT], state;
	DWORD_PTR window;
	const WCHAR *text;
	RECT place;
} parsed;

/* A window's number, which has as many bits as a pointer, or `default`. */
static BOOL window_of(const WCHAR *text, DWORD_PTR *window)
{
	*window = 0;
	if (!lstrcmpiW(text, L"default"))
		return TRUE;
	const BOOL below = *text == L'-';
	for (text += below; *text; ++text) {
		if (*text < L'0' || *text > L'9')
			return FALSE;
		*window = *window * 10 + (DWORD_PTR)(*text - L'0');
	}
	if (below)
		*window = 0u - *window;
	return TRUE;
}

/* The words of films that take something of their own with them. */
static MCIERROR take_film_word(const words *words, int *index, const keyword *found, parsed *parsed)
{
	if (found->kind == KIND_STATE) {
		parsed->state = found->value;
		return 0;
	}
	if (found->kind == KIND_RECT) {
		DWORD numbers[4];
		for (int each = 0; each < 4; ++each)
			if (*index == words->count || !number_of(words->word[(*index)++], &numbers[each]))
				return MCIERR_BAD_INTEGER;
		parsed->place = (RECT){(LONG)numbers[0], (LONG)numbers[1], (LONG)numbers[2], (LONG)numbers[3]};
		return 0;
	}
	if (*index == words->count)
		return found->kind == KIND_TEXT ? MCIERR_MISSING_STRING_ARGUMENT : MCIERR_NO_INTEGER;
	const WCHAR *const value = words->word[(*index)++];
	if (found->kind == KIND_TEXT) {
		parsed->text = value;
		return 0;
	}
	if (found->kind == KIND_WINDOW)
		return window_of(value, &parsed->window) ? 0 : MCIERR_BAD_INTEGER;
	return number_of(value, found->kind == KIND_STYLE ? &parsed->state : &parsed->words[found->value]) ? 0 : MCIERR_BAD_INTEGER;
}

static MCIERROR unknown_word(const words *words, int index, const parsed *parsed)
{
	for (size_t each = 0; parsed->film && each < sizeof constants / sizeof *constants; ++each)
		if (constants[each].message == parsed->message && (!*constants[each].text || matches(words, index, constants[each].text)))
			return MCIERR_BAD_CONSTANT;
	return MCIERR_UNRECOGNIZED_KEYWORD;
}

/* Reads the words after the device. */
static MCIERROR parse(const words *words, int index, parsed *parsed)
{
	while (index < words->count) {
		const keyword *found = NULL;
		const keyword *const known = parsed->film ? film_keywords : keywords;
		const size_t count = parsed->film ? sizeof film_keywords / sizeof *film_keywords : sizeof keywords / sizeof *keywords;
		int length = 0;
		for (size_t each = 0; each < count && !length; ++each) {
			if (known[each].message && known[each].message != parsed->message)
				continue;
			found = &known[each];
			/* The file a save names comes without a word before it. */
			length = *found->text ? matches(words, index, found->text) : 0;
			if (!*found->text)
				break;
		}
		if (!length && (!found || *found->text))
			return unknown_word(words, index, parsed);
		index += length;
		if (found->flag && (parsed->flags & found->flag) == found->flag && found->kind != KIND_ITEM)
			return MCIERR_DUPLICATE_FLAGS;
		parsed->flags |= found->flag;
		if (found->kind == KIND_ITEM) {
			parsed->item = found->value;
		} else if (found->kind == KIND_FORMAT) {
			parsed->set.dwTimeFormat = found->value;
		} else if (found->kind == KIND_AUDIO) {
			parsed->set.dwAudio = found->value;
		} else if (found->kind >= KIND_RECT) {
			const MCIERROR result = take_film_word(words, &index, found, parsed);
			if (result)
				return result;
		} else if (found->kind != KIND_FLAG) {
			if (index == words->count)
				return found->kind == KIND_TYPE || found->kind == KIND_ALIAS ? MCIERR_MISSING_STRING_ARGUMENT : MCIERR_NO_INTEGER;
			const WCHAR *value = words->word[index++];
			DWORD number = 0;
			if (found->kind == KIND_TYPE) {
				parsed->type = value;
				continue;
			}
			if (found->kind == KIND_ALIAS) {
				parsed->alias = value;
				continue;
			}
			if (!number_of(value, &number) && lstrcmpiW(value, L"pcm"))
				return MCIERR_BAD_INTEGER;
			if (found->flag == MCI_WAVE_SET_FORMATTAG && !number)
				number = WAVE_FORMAT_PCM;
			if (found->kind == KIND_FROM)
				parsed->from = number;
			else if (found->kind == KIND_TO)
				parsed->to = number;
			else if (found->kind == KIND_TRACK)
				parsed->track = number;
			else if (found->kind == KIND_NUMBER)
				/* The words of the structure have a spare one behind them, so each takes the whole number. */
				memcpy((BYTE *)&parsed->set + found->value, &number, sizeof number);
		}
	}
	return 0;
}

/* ----- Answers ----- */

typedef struct answer {
	WCHAR *out;
	UINT size;
	MCIERROR result;
} answer;

static void say(answer *answer, const WCHAR *text)
{
	if (!answer->out || !answer->size)
		return;
	lstrcpynW(answer->out, text, (int)answer->size);
	if ((UINT)lstrlenW(text) >= answer->size)
		answer->result = MCIERR_PARAM_OVERFLOW;
}

/* The digits of a number, at least so many of them; the place behind the last. */
static WCHAR *put_number(WCHAR *at, DWORD value, int least)
{
	WCHAR digits[10];
	int count = 0;
	do
		digits[count++] = (WCHAR)(L'0' + value % 10);
	while ((value /= 10) || count < least);
	while (count)
		*at++ = digits[--count];
	*at = 0;
	return at;
}

static void say_number(answer *answer, DWORD value)
{
	WCHAR text[12];
	put_number(text, value, 1);
	say(answer, text);
}

static void say_time(answer *answer, DWORD value, DWORD format)
{
	const int parts = format == MCI_FORMAT_TMSF || (format >= MCI_FORMAT_SMPTE_24 && format <= MCI_FORMAT_SMPTE_30DROP) ? 4 :
		format == MCI_FORMAT_MSF || format == MCI_FORMAT_HMS ? 3 : 0;
	WCHAR text[24], *at = text;
	if (!parts) {
		say_number(answer, value);
		return;
	}
	for (int part = 0; part < parts; ++part) {
		if (part)
			*at++ = L':';
		at = put_number(at, value >> (8 * part) & 0xff, 2);
	}
	say(answer, text);
}

static const WCHAR *format_name(DWORD format)
{
	static const WCHAR *const names[] = {L"milliseconds", L"hms", L"msf", L"frames", L"smpte 24", L"smpte 25", L"smpte 30", L"smpte 30 drop",
		L"bytes", L"samples", L"tmsf"};
	return format == MCI_SEQ_FORMAT_SONGPTR ? L"song pointer" : format <= MCI_FORMAT_TMSF ? names[format] : L"";
}

static void say_status(answer *answer, DWORD item, DWORD value, DWORD format)
{
	static const WCHAR *const modes[] = {L"not ready", L"stopped", L"playing", L"recording", L"seeking", L"paused", L"open"};
	switch (item) {
	case MCI_STATUS_LENGTH:
	case MCI_STATUS_POSITION:
		say_time(answer, value, format);
		break;
	case MCI_STATUS_MODE:
		say(answer, value >= MCI_MODE_NOT_READY && value <= MCI_MODE_OPEN ? modes[value - MCI_MODE_NOT_READY] : L"");
		break;
	case MCI_STATUS_MEDIA_PRESENT:
	case MCI_STATUS_READY:
		say(answer, value ? L"true" : L"false");
		break;
	case MCI_STATUS_TIME_FORMAT:
		say(answer, format_name(value));
		break;
	case MCI_WAVE_STATUS_FORMATTAG:
		if (value == WAVE_FORMAT_PCM) {
			say(answer, L"pcm");
			break;
		}
		/* fall through */
	default:
		say_number(answer, value);
		break;
	case MCI_SEQ_STATUS_PORT:
		if (value == (WORD)MIDI_MAPPER || value == MIDI_MAPPER)
			say(answer, L"mapper");
		else
			say_number(answer, value);
		break;
	case MCI_SEQ_STATUS_DIVTYPE:
		say(answer, value == MCI_SEQ_DIV_PPQN ? L"PPQN" : L"SMPTE");
		break;
	case MCI_SEQ_STATUS_SLAVE:
	case MCI_SEQ_STATUS_MASTER:
		say(answer, value == MCI_SEQ_FILE ? L"file" : L"none");
		break;
	}
}

/* ----- Running a command ----- */

/* The device of an open is a type, a file, or both with an exclamation mark between them. */
static MCIERROR run_open(const WCHAR *name, parsed *parsed, DWORD_PTR window, answer *answer)
{
	MCI_DGV_OPEN_PARMSW open = {window, 0, (WCHAR *)parsed->type, NULL, (WCHAR *)parsed->alias, parsed->state, (HWND)parsed->window};
	WCHAR *type = NULL;
	if (!lstrcmpiW(name, L"new")) {
		if (!parsed->alias)
			return MCIERR_NEW_REQUIRES_ALIAS;
		if (!parsed->type)
			return MCIERR_DEVICE_TYPE_REQUIRED;
		parsed->flags |= MCI_OPEN_ELEMENT;
		open.lpstrElementName = L"";
	} else if (!parsed->type) {
		const WCHAR *mark = name;
		while (*mark && *mark != L'!')
			++mark;
		if (*mark) {
			if (!(type = mci_copy(name)))
				return MCIERR_OUT_OF_MEMORY;
			type[mark - name] = 0;
			open.lpstrDeviceType = type;
			open.lpstrElementName = (WCHAR *)mark + 1;
			parsed->flags |= MCI_OPEN_TYPE | MCI_OPEN_ELEMENT;
		} else if (mci_driver_for(name)) {
			open.lpstrElementName = (WCHAR *)name;
			parsed->flags |= MCI_OPEN_ELEMENT;
		} else {
			open.lpstrDeviceType = (WCHAR *)name;
			parsed->flags |= MCI_OPEN_TYPE;
		}
	} else {
		open.lpstrElementName = (WCHAR *)name;
		parsed->flags |= MCI_OPEN_ELEMENT;
	}
	const MCIERROR result = mci_command(0, MCI_OPEN, parsed->flags, &open);
	if (type)
		FREE(type);
	if (!result)
		say_number(answer, open.wDeviceID);
	return result;
}

/* The names of the types themselves, which are not those of the drivers of each. */
static const struct { const WCHAR *name; UINT type; } type_names[] = {{L"cdaudio", MCI_DEVTYPE_CD_AUDIO}, {L"dat", MCI_DEVTYPE_DAT},
	{L"digitalvideo", MCI_DEVTYPE_DIGITAL_VIDEO}, {L"animation", MCI_DEVTYPE_ANIMATION}, {L"other", MCI_DEVTYPE_OTHER}, {L"overlay", MCI_DEVTYPE_OVERLAY},
	{L"scanner", MCI_DEVTYPE_SCANNER}, {L"sequencer", MCI_DEVTYPE_SEQUENCER}, {L"vcr", MCI_DEVTYPE_VCR}, {L"videodisc", MCI_DEVTYPE_VIDEODISC},
	{L"waveaudio", MCI_DEVTYPE_WAVEFORM_AUDIO}};

static MCIERROR run_sysinfo(const WCHAR *name, const parsed *parsed, answer *answer)
{
	WCHAR text[MAX_PATH] = L"";
	MCI_SYSINFO_PARMSW info = {0, text, MAX_PATH, parsed->track, 0};
	if (lstrcmpiW(name, L"all")) {
		for (size_t each = 0; each < sizeof type_names / sizeof *type_names; ++each)
			if (!lstrcmpiW(name, type_names[each].name))
				info.wDeviceType = type_names[each].type;
		if (!info.wDeviceType)
			return MCIERR_DEVICE_TYPE_REQUIRED;
	}
	const MCIERROR result = mci_command(0, MCI_SYSINFO, parsed->flags & ~(DWORD_PTR)MCI_NOTIFY, &info);
	if (!result && parsed->flags & MCI_SYSINFO_QUANTITY) {
		DWORD count;
		memcpy(&count, text, sizeof count);
		say_number(answer, count);
	} else if (!result) {
		say(answer, text);
	}
	return result;
}

static MCIERROR run_capability(MCIDEVICEID id, const parsed *parsed, answer *answer)
{
	MCI_GETDEVCAPS_PARMS caps = {0, 0, parsed->item};
	const MCIERROR result = mci_command(id, MCI_GETDEVCAPS, parsed->flags & ~(DWORD_PTR)MCI_NOTIFY, &caps);
	if (result)
		return result;
	if (parsed->item == MCI_GETDEVCAPS_DEVICE_TYPE)
		for (size_t each = 0; each < sizeof type_names / sizeof *type_names; ++each) {
			if (caps.dwReturn == type_names[each].type)
				say(answer, type_names[each].name);
		}
	else if (parsed->film && (parsed->item == MCI_DGV_GETDEVCAPS_MAX_WINDOWS || parsed->item == MCI_DGV_GETDEVCAPS_MAXIMUM_RATE ||
		parsed->item == MCI_DGV_GETDEVCAPS_MINIMUM_RATE))
		say_number(answer, caps.dwReturn);
	else if (parsed->film)
		say(answer, caps.dwReturn ? L"true" : L"false");
	else if (parsed->item == MCI_WAVE_GETDEVCAPS_INPUTS || parsed->item == MCI_WAVE_GETDEVCAPS_OUTPUTS)
		say_number(answer, caps.dwReturn);
	else
		say(answer, caps.dwReturn ? L"true" : L"false");
	return 0;
}

static void wide_number(WCHAR *at, DWORD_PTR value)
{
	WCHAR digits[20];
	int count = 0;
	do
		digits[count++] = (WCHAR)(L'0' + value % 10);
	while (value /= 10);
	while (count)
		*at++ = digits[--count];
	*at = 0;
}

/* A window's number has as many bits as a pointer; those of the status answers of films that are no numbers have words. */
static void say_film_status(answer *answer, DWORD item, DWORD_PTR value, DWORD format)
{
	WCHAR text[24];
	switch (item) {
	case MCI_DGV_STATUS_HWND:
	case MCI_DGV_STATUS_HPAL:
		wide_number(text, value);
		say(answer, text);
		break;
	case MCI_DGV_STATUS_AUDIO:
	case MCI_DGV_STATUS_VIDEO:
	case MCI_DGV_STATUS_SEEK_EXACTLY:
		say(answer, value ? L"on" : L"off");
		break;
	case MCI_DGV_STATUS_FORWARD:
	case MCI_DGV_STATUS_UNSAVED:
	case MCI_DGV_STATUS_WINDOW_VISIBLE:
	case MCI_DGV_STATUS_WINDOW_MINIMIZED:
	case MCI_DGV_STATUS_WINDOW_MAXIMIZED:
		say(answer, value ? L"true" : L"false");
		break;
	case MCI_DGV_STATUS_MONITOR:
		say(answer, value == MCI_DGV_MONITOR_FILE ? L"file" : L"input");
		break;
	case MCI_DGV_STATUS_PAUSE_MODE:
		item = MCI_STATUS_MODE;
		/* fall through */
	default:
		if (item < MCI_DGV_STATUS_AUDIO_INPUT)
			say_status(answer, item, (DWORD)value, format);
		else
			say_number(answer, (DWORD)value);
		break;
	}
}

/* The commands of films whose structures no other type has; FALSE for the others. */
static BOOL run_film(MCIDEVICEID id, const parsed *parsed, DWORD_PTR window, answer *answer, MCIERROR *result)
{
	union {
		MCI_DGV_RECT_PARMS place;
		MCI_DGV_UPDATE_PARMS update;
		MCI_DGV_WINDOW_PARMSW window;
		MCI_DGV_STEP_PARMS step;
		MCI_DGV_CUE_PARMS cue;
		MCI_DGV_SET_PARMS set;
		MCI_DGV_SETAUDIO_PARMSW sound;
		MCI_DGV_SETVIDEO_PARMSW picture;
		MCI_DGV_SIGNAL_PARMS signal;
		MCI_DGV_STATUS_PARMSW status;
		MCI_DGV_INFO_PARMSW info;
	} with;
	WCHAR text[MAX_PATH] = L"";
	memset(&with, 0, sizeof with);
	/* Every structure begins with the window to tell. */
	with.place.dwCallback = window;
	switch (parsed->message) {
	case MCI_WHERE:
	case MCI_PUT:
		with.place.rc = parsed->place;
		break;
	case MCI_UPDATE:
		with.update.rc = parsed->place;
		with.update.hDC = (HDC)parsed->window;
		break;
	case MCI_WINDOW:
		with.window.hWnd = (HWND)parsed->window;
		with.window.nCmdShow = parsed->state;
		with.window.lpstrText = (WCHAR *)parsed->text;
		break;
	case MCI_STEP: with.step.dwFrames = parsed->words[WORD_FRAMES]; break;
	case MCI_CUE: with.cue.dwTo = parsed->to; break;
	case MCI_SET:
		with.set.dwTimeFormat = parsed->set.dwTimeFormat;
		with.set.dwAudio = parsed->set.dwAudio;
		with.set.dwSpeed = parsed->words[WORD_VALUE];
		break;
	case MCI_SETAUDIO:
		with.sound.dwItem = MCI_DGV_SETAUDIO_VOLUME;
		with.sound.dwValue = parsed->words[WORD_VALUE];
		break;
	case MCI_SETVIDEO: with.picture.dwValue = parsed->words[WORD_VALUE]; break;
	case MCI_SIGNAL:
		with.signal.dwPosition = parsed->words[WORD_AT];
		with.signal.dwPeriod = parsed->words[WORD_EVERY];
		with.signal.dwUserParm = parsed->words[WORD_USER];
		break;
	case MCI_STATUS:
		with.status.dwItem = parsed->item;
		with.status.dwTrack = parsed->track;
		break;
	case MCI_INFO:
		with.info.lpstrReturn = text;
		with.info.dwRetSize = MAX_PATH;
		with.info.dwItem = parsed->item;
		break;
	default:
		return FALSE;
	}
	*result = mci_command(id, parsed->message, parsed->flags, &with);
	if (*result)
		return TRUE;
	if (parsed->message == MCI_WHERE) {
		const LONG parts[4] = {with.place.rc.left, with.place.rc.top, with.place.rc.right, with.place.rc.bottom};
		WCHAR *at = text;
		for (int each = 0; each < 4; ++each) {
			if (each)
				*at++ = L' ';
			if (parts[each] < 0)
				*at++ = L'-';
			at = put_number(at, parts[each] < 0 ? 0u - (DWORD)parts[each] : (DWORD)parts[each], 1);
		}
		say(answer, text);
	} else if (parsed->message == MCI_STATUS) {
		MCI_STATUS_PARMS format = {0, 0, MCI_STATUS_TIME_FORMAT, 0};
		if (!mci_command(id, MCI_STATUS, MCI_STATUS_ITEM, &format))
			say_film_status(answer, parsed->item, with.status.dwReturn, (DWORD)format.dwReturn);
	} else if (parsed->message == MCI_INFO) {
		say(answer, text);
	}
	return TRUE;
}

static MCIERROR run_device(MCIDEVICEID id, parsed *parsed, DWORD_PTR window, answer *answer)
{
	MCIERROR of_film;
	if (parsed->film && run_film(id, parsed, window, answer, &of_film))
		return of_film;
	switch (parsed->message) {
	case MCI_PLAY:
	case MCI_RECORD: {
		MCI_PLAY_PARMS play = {window, parsed->from, parsed->to};
		return mci_command(id, parsed->message, parsed->flags, &play);
	}
	case MCI_SEEK: {
		MCI_SEEK_PARMS seek = {window, parsed->to};
		return mci_command(id, MCI_SEEK, parsed->flags, &seek);
	}
	case MCI_STATUS: {
		MCI_STATUS_PARMS status = {window, 0, parsed->item, parsed->track}, format = {0, 0, MCI_STATUS_TIME_FORMAT, 0};
		const MCIERROR result = mci_command(id, MCI_STATUS, parsed->flags, &status);
		if (!result && !mci_command(id, MCI_STATUS, MCI_STATUS_ITEM, &format))
			say_status(answer, parsed->item, (DWORD)status.dwReturn, (DWORD)format.dwReturn);
		return result;
	}
	case MCI_SET:
		parsed->set.dwCallback = window;
		return mci_command(id, MCI_SET, parsed->flags, &parsed->set);
	case MCI_INFO: {
		WCHAR text[MAX_PATH] = L"";
		MCI_INFO_PARMSW info = {window, text, MAX_PATH};
		const MCIERROR result = mci_command(id, MCI_INFO, parsed->flags, &info);
		if (!result)
			say(answer, text);
		return result;
	}
	case MCI_GETDEVCAPS:
		return run_capability(id, parsed, answer);
	case MCI_SAVE: {
		MCI_SAVE_PARMSW save = {window, parsed->alias};
		return mci_command(id, MCI_SAVE, parsed->flags, &save);
	}
	default: {
		MCI_GENERIC_PARMS generic = {window};
		return mci_command(id, parsed->message, parsed->flags, &generic);
	}
	}
}

static MCIERROR run_words(const words *words, HWND window, answer *answer)
{
	parsed parsed;
	memset(&parsed, 0, sizeof parsed);
	if (!words->count)
		return MCIERR_MISSING_COMMAND_STRING;
	for (size_t each = 0; each < sizeof commands / sizeof *commands; ++each)
		if (!lstrcmpiW(words->word[0], commands[each].text))
			parsed.message = commands[each].message;
	const WCHAR *const name = words->count > 1 ? words->word[1] : NULL;
	MCIDEVICEID id = 0;
	const mci_driver *type = NULL;
	if (name && parsed.message != MCI_OPEN && parsed.message != MCI_SYSINFO) {
		/* What the words mean depends on the type of the device. */
		if ((id = mciGetDeviceIDW(name)) && id != MCI_ALL_DEVICE_ID) {
			EnterCriticalSection(&mci_lock);
			const mci_device *const device = mci_find(id);
			type = device ? device->driver : NULL;
			LeaveCriticalSection(&mci_lock);
		} else if (!id && !(type = mci_driver_named(name))) {
			type = mci_driver_for(name);
		}
		parsed.film = type && type->type == MCI_DEVTYPE_DIGITAL_VIDEO;
		for (size_t each = 0; parsed.film && each < sizeof film_commands / sizeof *film_commands; ++each)
			if (!lstrcmpiW(words->word[0], film_commands[each].text))
				parsed.message = film_commands[each].message;
	}
	if (!parsed.message)
		return MCIERR_UNRECOGNIZED_COMMAND;
	if (!name)
		return MCIERR_MISSING_DEVICE_NAME;
	if (parsed.film && unread(parsed.message)) {
		MCI_GENERIC_PARMS generic = {(DWORD_PTR)window};
		return id ? mci_command(id, parsed.message, 0, &generic) : MCIERR_ILLEGAL_FOR_AUTO_OPEN;
	}
	const MCIERROR read = parse(words, 2, &parsed);
	if (read)
		return read;
	if (parsed.message == MCI_OPEN)
		return run_open(name, &parsed, (DWORD_PTR)window, answer);
	if (parsed.message == MCI_SYSINFO)
		return run_sysinfo(name, &parsed, answer);
	BOOL automatic = FALSE;
	if (!id && parsed.message == MCI_GETDEVCAPS && mci_driver_named(name)) {
		/* What a type can do is asked of a device that is open for no longer than that. */
		MCI_OPEN_PARMSW open = {0, 0, name, NULL, NULL};
		const MCIERROR opened = mci_command(0, MCI_OPEN, MCI_OPEN_TYPE, &open);
		if (opened)
			return opened;
		id = open.wDeviceID;
		automatic = TRUE;
	} else if (!id) {
		/* A command that names a file nobody opened opens it for itself; the ones that need it open before cannot. */
		if (!mci_driver_for(name) || parsed.message == MCI_CLOSE)
			return mci_driver_named(name) && parsed.message != MCI_CLOSE ? MCIERR_ILLEGAL_FOR_AUTO_OPEN : MCIERR_INVALID_DEVICE_NAME;
		if (parsed.message == MCI_STOP || parsed.message == MCI_PAUSE || parsed.message == MCI_RESUME || parsed.message == MCI_SET)
			return MCIERR_ILLEGAL_FOR_AUTO_OPEN;
		if (parsed.flags & MCI_NOTIFY)
			return MCIERR_NOTIFY_ON_AUTO_OPEN;
		const MCIERROR opened = mci_open_automatic(name, &id);
		if (opened)
			return opened;
		automatic = TRUE;
	}
	const MCIERROR result = run_device(id, &parsed, (DWORD_PTR)window, answer);
	/* One that plays closes by itself at the end. */
	if (automatic && (result || (parsed.message != MCI_PLAY && parsed.message != MCI_RECORD)))
		mci_command(id, MCI_CLOSE, 0, NULL);
	else if (automatic && type && type->library)
		mci_close_when_done(id);
	return result;
}

EXPORT MCIERROR WINAPI mciSendStringW(LPCWSTR command, LPWSTR out, UINT size, HWND window)
{
	answer answer = {out, size, 0};
	words words;
	if (!command)
		return MCIERR_MISSING_COMMAND_STRING;
	if (out && size)
		*out = 0;
	MCIERROR result = cut(command, &words);
	if (!result)
		result = run_words(&words, window, &answer);
	if (words.text)
		FREE(words.text);
	return result ? result : answer.result;
}

EXPORT MCIERROR WINAPI mciSendStringA(LPCSTR command, LPSTR out, UINT size, HWND window)
{
	if (!command)
		return MCIERR_MISSING_COMMAND_STRING;
	const int length = MultiByteToWideChar(CP_ACP, 0, command, -1, NULL, 0);
	WCHAR *wide = length > 0 ? ALLOC((SIZE_T)length * sizeof *wide) : NULL, *text = out && size ? ALLOC((SIZE_T)size * sizeof *text) : NULL;
	MCIERROR result = MCIERR_OUT_OF_MEMORY;
	if (wide && (text || !out || !size)) {
		MultiByteToWideChar(CP_ACP, 0, command, -1, wide, length);
		result = mciSendStringW(wide, text, text ? size : 0, window);
		if (text && !WideCharToMultiByte(CP_ACP, 0, text, -1, out, (int)size, NULL, NULL))
			out[size - 1] = 0;
	}
	if (wide)
		FREE(wide);
	if (text)
		FREE(text);
	return result;
}

/* The texts from MCIERR_BASE on; a gap is a number no error has. */
static const WCHAR *const errors[] = {
	NULL, L"The device ID is not one of an open device.", NULL, L"The command has a word the device does not know.", NULL,
	L"The command is not known.", L"The device has a hardware problem.", L"The device is not open or not known.", L"There is not enough memory.",
	L"The device name is already used as an alias by this program.", L"The driver of the device cannot be loaded.",
	L"No command was given.", L"The answer does not fit in the buffer given for it.", L"The command needs a text after one of its words.",
	L"A number in the command is not valid.", L"The command could not be read.", L"The device driver has an internal problem.",
	L"The command needs a parameter that is missing.", L"The device does not know this command.", L"The file cannot be found.",
	L"The device is not ready.", L"The Media Control Interface has an internal problem.", L"The device driver has a problem.",
	L"The command cannot be used with 'all'.", L"More than one device reported an error.", L"The file's extension has no device type.",
	L"A parameter is out of the range of the command.", NULL, L"The parameters cannot be used together.", NULL, L"The file cannot be saved.",
	L"The command needs a device type.", L"The device is being closed.", L"The alias is already used by this program.",
	L"A constant in the command is not valid.", L"The device is in use; open it as shareable each time.",
	L"The command needs the name of a device, a file or an alias.", L"The device does not count time in this format.",
	L"A quotation mark is not closed.", L"A word is given twice.", L"The file cannot be played by this device.",
	L"The command came with no parameter block.", L"A file without a name cannot be saved.", L"A new file needs an alias.",
	L"'notify' cannot be used with a device opened by the command itself.", L"No file name can be used with this device.",
	L"The device cannot do this now.", L"The command cannot be used with a device it would open itself.", L"The file name is not valid.",
	L"The command has something after its end.", L"The device is not installed on this system.", L"The CD drive cannot be read.",
	L"The CD drive cannot be set.", L"The drive cannot be changed.", L"The device name is too long.", L"The device number is too long.",
	L"The command needs a number after one of its words.", NULL, NULL, NULL, NULL, NULL, NULL, NULL,
	L"Every wave output that can play this file is in use.", L"The wave output chosen is in use.", L"Every wave input that can record this is in use.",
	L"The wave input chosen is in use.", L"Any wave output may be used.", L"Any wave input may be used.",
	L"No wave output can play this file.", L"The wave output chosen cannot play this file.", L"No wave input can record in this format.",
	L"The wave input chosen cannot record in this format.", NULL, NULL, NULL, NULL, NULL, NULL,
	L"The time formats of the song pointer and SMPTE cannot be used for one another.", L"The MIDI port is in use.", L"The MIDI port does not exist.",
	L"The MIDI mapper has no device.", L"The MIDI port has a problem.", L"No timer is left.", L"No MIDI port was chosen.",
	L"There is no MIDI device on this system.", NULL, NULL, L"There is no window to show the file in.", L"The window cannot be made.",
	L"The file cannot be read.", L"The file cannot be written.", L"The media has no identity."};

EXPORT BOOL WINAPI mciGetErrorStringW(MCIERROR error, LPWSTR text, UINT size)
{
	const DWORD index = LOWORD(error) - MCIERR_BASE;
	if (!text || !size)
		return FALSE;
	const BOOL known = !error || (LOWORD(error) >= MCIERR_BASE && index < sizeof errors / sizeof *errors && errors[index]);
	lstrcpynW(text, !error ? L"The command was carried out." : known ? errors[index] : L"", (int)size);
	return known;
}

EXPORT BOOL WINAPI mciGetErrorStringA(MCIERROR error, LPSTR text, UINT size)
{
	WCHAR wide[128];
	if (!text || !size)
		return FALSE;
	const BOOL known = mciGetErrorStringW(error, wide, 128);
	ascii_from_wide(text, size, wide);
	return known;
}
