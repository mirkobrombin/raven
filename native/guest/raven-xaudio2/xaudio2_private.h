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
#include <string.h>
#include "../../nt/raven_audio.h"

typedef struct engine engine;
typedef struct voice voice;

enum voice_kind { SOURCE_VOICE, SUBMIX_VOICE, MASTERING_VOICE };

/* A destination of a voice, with its matrix of destination channels by the voice's channels. */
typedef struct send {
	voice *target;
	float *matrix;
} send;

/* A buffer a source voice queued, with the loops it has yet to play. */
typedef struct queued {
	XAUDIO2_BUFFER buffer;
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
	UINT32 channels, rate, stage, flags, mask;
	float volume, *channel_volumes;
	/* The filter of a voice made with XAUDIO2_VOICE_USEFILTER, and its low-pass and band-pass state for each channel. */
	XAUDIO2_FILTER_PARAMETERS filter;
	float *filter_state;
	UINT32 sends;
	send *outputs;
	/* What the voices that send here mixed in this pass: channels by frames of the quantum at this voice's rate. */
	float *input;
	UINT32 input_frames;
	/* Source voices: their format, their queue, where they read in the buffer at its head, and their resampling. */
	WAVEFORMATEXTENSIBLE format;
	UINT32 sample_bytes;
	BOOL is_float, started;
	IXAudio2VoiceCallback *callback;
	float ratio, max_ratio;
	queued queue[XAUDIO2_MAX_QUEUED_BUFFERS];
	UINT32 head, count;
	/* The contexts of the buffers FlushSourceBuffers removed, whose OnBufferEnd the next processing pass calls. */
	void *flushed[XAUDIO2_MAX_QUEUED_BUFFERS];
	UINT32 flushed_count;
	/* Where the voice is between the frames in last (the one before, then the one after), in frames of its own. */
	double position;
	UINT64 played;
	float *last;
};

struct engine {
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

static inline engine *engine_from(IXAudio2 *iface) { return CONTAINING_RECORD(iface, engine, IXAudio2_iface); }
static inline voice *voice_from(void *iface) { return CONTAINING_RECORD(iface, voice, iface); }
