/* SPDX-License-Identifier: MIT
 *
 * XAudio2 2.9: an engine whose thread runs one processing pass for each quantum of the mastering voice (a hundredth of a second, as
 * XAUDIO2_QUANTUM_DENOMINATOR sets it), in which each started source voice reads its buffers, resampled to the rate of the voices it sends
 * to, and each submix voice in the order of its processing stage, into the mastering voice, whose mix goes to one stream of the engine.
 * One lock of the engine guards its voices; the callbacks run on its thread under it, as XAudio2 runs them on its own.
 */
#ifndef RAVEN_XAUDIO2_PRIVATE_H
#define RAVEN_XAUDIO2_PRIVATE_H

#define COBJMACROS
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <mmreg.h>
#include <xaudio2.h>
#include <xapo.h>
#include <string.h>
#include "../../nt/raven_audio.h"

/* The coefficient pairs an ADPCM format may carry: the standard seven, and some more. */
#define ADPCM_MAX_COEFFICIENTS 32

typedef struct engine engine;
typedef struct voice voice;

enum voice_kind { SOURCE_VOICE, SUBMIX_VOICE, MASTERING_VOICE };

/* A destination of a voice, with its matrix of destination channels by the voice's channels. */
typedef struct send {
	voice *target;
	float *matrix;
} send;

/* An effect of a voice's chain, locked for its channels in and out, with its parameters when it has them. */
typedef struct effect {
	IXAPO *xapo;
	IXAPOParameters *parameters;
	UINT32 in_channels, out_channels;
	BOOL in_place, enabled;
} effect;

/* A buffer a source voice queued, with the loops it has yet to play. */
typedef struct queued {
	XAUDIO2_BUFFER buffer;
	/* For xWMA, the frames its packets decoded to, which the buffer's audio data points at; the voice owns them. */
	float *decoded;
	UINT32 loops_left, cursor;
	BOOL started;
} queued;

struct voice {
	/* IXAudio2SourceVoice, IXAudio2SubmixVoice and IXAudio2MasteringVoice begin with the methods of IXAudio2Voice. */
	union {
		IXAudio2Voice voice;
		IXAudio2SourceVoice source;
		IXAudio2SubmixVoice submix;
		IXAudio2MasteringVoice mastering;
	} iface;
	enum voice_kind kind;
	engine *engine;
	voice *next;
	/* The channels the voice takes and those it sends, which are the last effect's in its chain, and a volume for each of these. */
	UINT32 channels, out_channels, rate, stage, flags, mask;
	float volume, *channel_volumes;
	/* The filter of a voice made with XAUDIO2_VOICE_USEFILTER, and its low-pass and band-pass state for each channel. */
	XAUDIO2_FILTER_PARAMETERS filter;
	float *filter_state;
	/* The effect chain, and two buffers of frames at its widest for the effects that do not run in place. */
	effect *effects;
	UINT32 effect_count, effect_floats;
	float *effect_buffers[2];
	UINT32 sends;
	send *outputs;
	/* What the voices that send here mixed in this pass: channels by frames of the quantum at this voice's rate. */
	float *input;
	UINT32 input_frames;
	/* Source voices: their format, their queue, where they read in the buffer at its head, and their resampling. */
	WAVEFORMATEXTENSIBLE format;
	/* The bytes of a sample and of a frame (or of an ADPCM block) in the buffers it reads, which for xWMA are the decoded floats. */
	UINT32 sample_bytes, frame_bytes;
	BOOL is_float, started, wma;
	IXAudio2VoiceCallback *callback;
	float ratio, max_ratio;
	queued queue[XAUDIO2_MAX_QUEUED_BUFFERS];
	UINT32 head, count;
	/* The contexts of the buffers FlushSourceBuffers removed, whose OnBufferEnd the next processing pass calls. */
	void *flushed[XAUDIO2_MAX_QUEUED_BUFFERS];
	UINT32 flushed_count;
	/* Microsoft ADPCM: the samples of a channel in a block (none for PCM and float), the format's coefficient pairs, and the block
	 * decoded last, which data names. */
	UINT32 block_frames, coefficient_count;
	short coefficients[ADPCM_MAX_COEFFICIENTS][2];
	const BYTE *decoded_from;
	short decoded[512 * 2];
	/* Where the voice is between the frames in last (the one before, then the one after), in frames of its own. */
	double position;
	UINT64 played;
	float *last;
};

struct engine {
	/* The interface of XAudio2 2.0 to 2.7 (see older.c), and which of those the engine is; nine is the one here. */
	const void *older;
	UINT32 version;
	IXAudio2 IXAudio2_iface;
	IXAudio2Extension IXAudio2Extension_iface;
	LONG refs;
	CRITICAL_SECTION lock;
	voice *voices, *mastering;
	IXAudio2EngineCallback *callbacks[16];
	UINT32 callback_count;
	BOOL started, running;
	HANDLE stream, period_event, quit_event, thread;
	RavenAudioShared *shared;
	/* Frames of the mastering voice's format handed to the stream, and one quantum of them being mixed. */
	UINT64 mixed;
	float *pass, *scratch;
	UINT32 scratch_size;
	XAUDIO2_PERFORMANCE_DATA performance;
};

typedef struct builtin builtin;

/* What one kind of the XAPOs xaudio2_9.dll makes does: its class, registration flags and size of parameters; whether it takes so many
 * channels in and gives so many at a rate; its state for those, made when it is locked; its pass, told when its input is silent; and,
 * where it has them, its initial data, its reset, the parameters it finds valid, a change of them, and what it reads back instead. An
 * effect with a tail, as a reverb or an echo, gives sound after its input goes silent. */
typedef struct builtin_class {
	const GUID *clsid;
	UINT32 flags, parameters_size;
	BOOL tail;
	BOOL (*formats)(UINT32 in, UINT32 out, UINT32 rate);
	HRESULT (*lock)(builtin *self);
	void (*process)(builtin *self, const float *in, float *out, UINT32 frames, BOOL silent);
	HRESULT (*initialize)(builtin *self, const void *data, UINT32 size);
	void (*reset)(builtin *self);
	BOOL (*valid)(const builtin *self, const void *parameters);
	void (*changed)(builtin *self);
	void (*read)(builtin *self, void *parameters, UINT32 size);
	/* Parameters of an earlier version, known by their size, made its own, or its own made them when back; FALSE for other sizes. */
	BOOL (*convert)(void *own, void *earlier, UINT32 size, BOOL back);
} builtin_class;

/* One of them: its interfaces, the formats it is locked for, a bound its initial data may set, as the echo's longest delay, its
 * parameters after it, and its state, which it allocates on the heap. */
struct builtin {
	IXAPO IXAPO_iface;
	IXAPOParameters IXAPOParameters_iface;
	LONG refs;
	const builtin_class *class;
	CRITICAL_SECTION lock;
	UINT32 in_channels, out_channels, rate, max_frames;
	float bound;
	void *parameters, *state;
};

static inline engine *engine_from(IXAudio2 *iface) { return CONTAINING_RECORD(iface, engine, IXAudio2_iface); }
static inline voice *voice_from(void *iface) { return CONTAINING_RECORD(iface, voice, iface); }

/* voice.c: a new voice of the engine with the methods of its kind, sending to the mastering voice unless sends says otherwise, and its
 * end. */
HRESULT voice_create(engine *engine, enum voice_kind kind, UINT32 channels, UINT32 rate, DWORD mask, UINT32 flags, UINT32 stage,
	const XAUDIO2_VOICE_SENDS *sends, const XAUDIO2_EFFECT_CHAIN *effects, voice **out);
/* The rate a voice's effects run at: a source voice's is that of the first voice it sends to, given or the mastering one. */
UINT32 voice_processing_rate(const voice *voice, const XAUDIO2_VOICE_SENDS *sends);
HRESULT voice_set_outputs(voice *voice, const XAUDIO2_VOICE_SENDS *sends);
void voice_free(voice *voice);
/* effects.c: a new effect chain of a voice, which only a voice being made may let change its output channels; the chain's end; and one
 * pass of frames through it, giving the frames it ends with. */
HRESULT effects_set(voice *voice, const XAUDIO2_EFFECT_CHAIN *chain, UINT32 rate, BOOL creating);
void effects_free(voice *voice);
float *effects_run(voice *voice, float *frames, UINT32 count);
/* effects.c: the methods of every voice on its effects. */
HRESULT WINAPI effect_chain(IXAudio2Voice *iface, const XAUDIO2_EFFECT_CHAIN *chain);
HRESULT WINAPI effect_enable(IXAudio2Voice *iface, UINT32 index, UINT32 operation_set);
HRESULT WINAPI effect_disable(IXAudio2Voice *iface, UINT32 index, UINT32 operation_set);
void WINAPI effect_state(IXAudio2Voice *iface, UINT32 index, BOOL *enabled);
HRESULT WINAPI effect_set_parameters(IXAudio2Voice *iface, UINT32 index, const void *parameters, UINT32 size, UINT32 operation_set);
HRESULT WINAPI effect_get_parameters(IXAudio2Voice *iface, UINT32 index, void *parameters, UINT32 size);
/* xapo.c: a new XAPO of a class, with its parameters from defaults, which may be NULL. */
HRESULT builtin_create(const builtin_class *class, const void *defaults, IUnknown **out);
/* fx.c, meter.c and reverb.c: what the library gives by name. */
HRESULT __cdecl CreateFX(REFCLSID clsid, IUnknown **out, const void *initial, UINT32 size);
HRESULT WINAPI CreateAudioVolumeMeter(IUnknown **out);
HRESULT WINAPI CreateAudioReverb(IUnknown **out);
/* reverb.c: the parameters of the reverb of 2.9. */
#pragma pack(push, 1)
typedef struct reverb_parameters {
	float wet_dry_mix;
	UINT32 reflections_delay;
	BYTE reverb_delay, rear_delay, side_delay, position_left, position_right, matrix_left, matrix_right, early_diffusion, late_diffusion,
		low_eq_gain, low_eq_cutoff, high_eq_gain, high_eq_cutoff;
	float room_filter_frequency, room_filter_main, room_filter_hf, reflections_gain, reverb_gain, decay_time, density, room_size;
	BOOL disable_late_field;
} reverb_parameters;
#pragma pack(pop)
/* reverb.c: xapofx.h's reverb, which CreateFX makes. */
HRESULT fx_reverb_create(IUnknown **out);
/* voice.c: the methods of a source voice, which those of every voice begin. */
extern const IXAudio2SourceVoiceVtbl source_voice_vtbl;
/* source.c: the methods of a source voice beyond those of every voice, and its format. */
HRESULT WINAPI source_start(IXAudio2SourceVoice *iface, UINT32 flags, UINT32 operation_set);
HRESULT WINAPI source_stop(IXAudio2SourceVoice *iface, UINT32 flags, UINT32 operation_set);
HRESULT WINAPI source_submit(IXAudio2SourceVoice *iface, const XAUDIO2_BUFFER *buffer, const XAUDIO2_BUFFER_WMA *wma);
HRESULT WINAPI source_flush(IXAudio2SourceVoice *iface);
HRESULT WINAPI source_discontinuity(IXAudio2SourceVoice *iface);
HRESULT WINAPI source_exit_loop(IXAudio2SourceVoice *iface, UINT32 operation_set);
void WINAPI source_state(IXAudio2SourceVoice *iface, XAUDIO2_VOICE_STATE *state, UINT32 flags);
HRESULT WINAPI source_set_ratio(IXAudio2SourceVoice *iface, float ratio, UINT32 operation_set);
void WINAPI source_get_ratio(IXAudio2SourceVoice *iface, float *ratio);
HRESULT WINAPI source_set_rate(IXAudio2SourceVoice *iface, UINT32 rate);
HRESULT source_format(const WAVEFORMATEX *format, DWORD *mask);
void source_take_format(voice *voice, const WAVEFORMATEX *format);
/* The frames of a buffer, the bytes that hold a count of them from a block's start, and one frame of the buffer as floats. */
UINT32 source_frames(const voice *voice, const XAUDIO2_BUFFER *buffer);
UINT64 source_bytes(const voice *voice, UINT64 frames);
void source_frame(voice *voice, const BYTE *data, UINT32 index, float *out);
/* voice.c: the channel mask of a count of channels where a format gives none: mono, stereo, 2.1, quad, 4.1, 5.1, 6.1 and 7.1. */
DWORD default_mask(UINT32 channels);
/* older.c: whether an identifier is that of a XAPO's interface or of its parameters', in XAudio2 up to 2.7 or since, and the methods of a
 * voice of an engine of 2.0 to 2.7. */
BOOL is_xapo(REFIID iid);
BOOL is_xapo_parameters(REFIID iid);
extern const GUID older_xapo, older_xapo_parameters;
const void *older_voice(enum voice_kind kind, UINT32 version);
/* older.c: whether there is an output, with its identifier, its name and its format where they are asked for; and the engine behind an
 * interface of any version that this library made, or NULL. */
enum { OUTPUT_TEXT = 256 };
BOOL default_output(WCHAR *id, WCHAR *name, WAVEFORMATEXTENSIBLE *format);
engine *engine_given(void *iface);
HRESULT WINAPI raven_older_class_object(REFCLSID clsid, REFIID iid, void **out);
/* mix.c: one processing pass of the engine into frames of the mastering voice's channels, and the callbacks of a source voice's queue. */
void mix_pass(engine *engine, float *out);
/* engine.c: the methods of the engine. */
extern const IXAudio2Vtbl engine_vtbl;
/* stream.c: the engine's stream of the mastering voice's format and the thread that fills it. */
HRESULT stream_open(engine *engine);
void stream_close(engine *engine);

#endif
