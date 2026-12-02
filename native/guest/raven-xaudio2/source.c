/* SPDX-License-Identifier: MIT
 *
 * A source voice: its format, the queue of the buffers it plays in order, at most XAUDIO2_MAX_QUEUED_BUFFERS of them counting the one it
 * plays, and its frequency ratio. Start and Stop take effect at the next processing pass; FlushSourceBuffers removes the buffers that
 * wait, and the one playing too when the voice is stopped, and their OnBufferEnd comes in that pass.
 */
#include "xaudio2_private.h"
#include "../raven-audio/samples.h"

/* Integer PCM of 8, 16, 24 or 32 bits or 32-bit float, plain or extensible, in whole frames; a mask an extensible format gives is kept. */
HRESULT source_format(const WAVEFORMATEX *format, DWORD *mask)
{
	static const GUID subtype_base = {0x00000000, 0x0000, 0x0010, {0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71}};
	WORD tag = format->wFormatTag;
	*mask = 0;
	if (tag == WAVE_FORMAT_EXTENSIBLE) {
		const WAVEFORMATEXTENSIBLE *extensible = (const WAVEFORMATEXTENSIBLE *)format;
		if (format->cbSize < sizeof(WAVEFORMATEXTENSIBLE) - sizeof(WAVEFORMATEX))
			return E_INVALIDARG;
		GUID sub = extensible->SubFormat;
		sub.Data1 = 0;
		if (memcmp(&sub, &subtype_base, sizeof sub) || extensible->SubFormat.Data1 > 0xffff)
			return E_INVALIDARG;
		tag = (WORD)extensible->SubFormat.Data1;
		if (__builtin_popcount(extensible->dwChannelMask) == format->nChannels)
			*mask = extensible->dwChannelMask;
	}
	const WORD bits = format->wBitsPerSample;
	if (tag == WAVE_FORMAT_ADPCM || tag == WAVE_FORMAT_WMAUDIO2 || tag == WAVE_FORMAT_WMAUDIO3) {
		OutputDebugStringA("raven-xaudio2: ADPCM and xWMA voices are not available\n");
		return E_NOTIMPL;
	}
	if (!(tag == WAVE_FORMAT_PCM && (bits == 8 || bits == 16 || bits == 24 || bits == 32)) && !(tag == WAVE_FORMAT_IEEE_FLOAT && bits == 32))
		return E_INVALIDARG;
	if (!format->nChannels || format->nChannels > XAUDIO2_MAX_AUDIO_CHANNELS || format->nBlockAlign != format->nChannels * bits / 8 ||
		format->nSamplesPerSec < XAUDIO2_MIN_SAMPLE_RATE || format->nSamplesPerSec > XAUDIO2_MAX_SAMPLE_RATE)
		return E_INVALIDARG;
	return S_OK;
}

void source_take_format(voice *self, const WAVEFORMATEX *format)
{
	const size_t size = format->wFormatTag == WAVE_FORMAT_EXTENSIBLE ? sizeof(WAVEFORMATEXTENSIBLE) : sizeof(WAVEFORMATEX);
	memcpy(&self->format, format, size);
	self->format.Format.cbSize = (WORD)(size - sizeof(WAVEFORMATEX));
	self->sample_bytes = format->wBitsPerSample / 8;
	self->is_float = format->wFormatTag == WAVE_FORMAT_IEEE_FLOAT ||
		(format->wFormatTag == WAVE_FORMAT_EXTENSIBLE && ((const WAVEFORMATEXTENSIBLE *)format)->SubFormat.Data1 == WAVE_FORMAT_IEEE_FLOAT);
}

UINT32 source_frames(const voice *self, const XAUDIO2_BUFFER *buffer)
{
	return buffer->AudioBytes / self->format.Format.nBlockAlign;
}

UINT64 source_bytes(const voice *self, UINT64 frames)
{
	return frames * self->format.Format.nBlockAlign;
}

void source_frame(voice *self, const BYTE *data, UINT32 index, float *out)
{
	const BYTE *at = data + (SIZE_T)index * self->format.Format.nBlockAlign;
	for (UINT32 channel = 0; channel < self->channels; ++channel)
		out[channel] = sample_of(at + channel * self->sample_bytes, self->sample_bytes, self->is_float);
}

#define SOURCE voice *self = voice_from(iface); engine *owner = self->engine

HRESULT WINAPI source_start(IXAudio2SourceVoice *iface, UINT32 flags, UINT32 operation_set)
{
	SOURCE;
	if (flags)
		return E_INVALIDARG;
	EnterCriticalSection(&owner->lock);
	self->started = TRUE;
	LeaveCriticalSection(&owner->lock);
	return S_OK;
}

HRESULT WINAPI source_stop(IXAudio2SourceVoice *iface, UINT32 flags, UINT32 operation_set)
{
	SOURCE;
	if (flags & ~XAUDIO2_PLAY_TAILS)
		return E_INVALIDARG;
	EnterCriticalSection(&owner->lock);
	self->started = FALSE;
	LeaveCriticalSection(&owner->lock);
	return S_OK;
}

HRESULT WINAPI source_submit(IXAudio2SourceVoice *iface, const XAUDIO2_BUFFER *buffer, const XAUDIO2_BUFFER_WMA *wma)
{
	SOURCE;
	if (!buffer || !buffer->AudioBytes || !buffer->pAudioData || buffer->AudioBytes > XAUDIO2_MAX_BUFFER_BYTES ||
		buffer->Flags & ~XAUDIO2_END_OF_STREAM)
		return XAUDIO2_E_INVALID_CALL;
	const UINT32 frames = source_frames(self, buffer);
	const UINT32 end = buffer->PlayLength ? buffer->PlayBegin + buffer->PlayLength : frames;
	const UINT32 loop_end = buffer->LoopLength ? buffer->LoopBegin + buffer->LoopLength : end;
	if (buffer->AudioBytes % self->format.Format.nBlockAlign || buffer->PlayBegin >= frames || end > frames || end < buffer->PlayBegin)
		return XAUDIO2_E_INVALID_CALL;
	if (buffer->LoopCount && (buffer->LoopCount > XAUDIO2_MAX_LOOP_COUNT && buffer->LoopCount != XAUDIO2_LOOP_INFINITE))
		return XAUDIO2_E_INVALID_CALL;
	if (buffer->LoopCount && (buffer->LoopBegin >= end || loop_end > end || loop_end <= buffer->PlayBegin))
		return XAUDIO2_E_INVALID_CALL;
	HRESULT result = S_OK;
	EnterCriticalSection(&owner->lock);
	if (self->count == XAUDIO2_MAX_QUEUED_BUFFERS)
		result = XAUDIO2_E_INVALID_CALL;
	else {
		queued *slot = self->queue + (self->head + self->count++) % XAUDIO2_MAX_QUEUED_BUFFERS;
		slot->buffer = *buffer;
		slot->loops_left = buffer->LoopCount;
		slot->cursor = buffer->PlayBegin;
		slot->started = FALSE;
	}
	LeaveCriticalSection(&owner->lock);
	return result;
}

HRESULT WINAPI source_flush(IXAudio2SourceVoice *iface)
{
	SOURCE;
	EnterCriticalSection(&owner->lock);
	const UINT32 keep = self->started && self->count && self->queue[self->head].started;
	while (self->count > keep) {
		const queued *last = self->queue + (self->head + --self->count) % XAUDIO2_MAX_QUEUED_BUFFERS;
		self->flushed[self->flushed_count++] = last->buffer.pContext;
	}
	if (!self->count)
		self->position = 1;
	LeaveCriticalSection(&owner->lock);
	return S_OK;
}

/* The last buffer queued ends the stream, as if it had been submitted with XAUDIO2_END_OF_STREAM. */
HRESULT WINAPI source_discontinuity(IXAudio2SourceVoice *iface)
{
	SOURCE;
	EnterCriticalSection(&owner->lock);
	if (self->count)
		self->queue[(self->head + self->count - 1) % XAUDIO2_MAX_QUEUED_BUFFERS].buffer.Flags |= XAUDIO2_END_OF_STREAM;
	LeaveCriticalSection(&owner->lock);
	return S_OK;
}

/* The buffer playing finishes the loop it is in and plays on to its end. */
HRESULT WINAPI source_exit_loop(IXAudio2SourceVoice *iface, UINT32 operation_set)
{
	SOURCE;
	EnterCriticalSection(&owner->lock);
	if (self->count)
		self->queue[self->head].loops_left = 0;
	LeaveCriticalSection(&owner->lock);
	return S_OK;
}

void WINAPI source_state(IXAudio2SourceVoice *iface, XAUDIO2_VOICE_STATE *state, UINT32 flags)
{
	SOURCE;
	if (!state)
		return;
	EnterCriticalSection(&owner->lock);
	state->pCurrentBufferContext = self->count ? self->queue[self->head].buffer.pContext : NULL;
	state->BuffersQueued = self->count;
	state->SamplesPlayed = flags & XAUDIO2_VOICE_NOSAMPLESPLAYED ? 0 : self->played;
	LeaveCriticalSection(&owner->lock);
}

HRESULT WINAPI source_set_ratio(IXAudio2SourceVoice *iface, float ratio, UINT32 operation_set)
{
	SOURCE;
	if (ratio != ratio || ratio < XAUDIO2_MIN_FREQ_RATIO || ratio > XAUDIO2_MAX_FREQ_RATIO)
		return E_INVALIDARG;
	EnterCriticalSection(&owner->lock);
	self->ratio = ratio > self->max_ratio ? self->max_ratio : ratio;
	LeaveCriticalSection(&owner->lock);
	return S_OK;
}

void WINAPI source_get_ratio(IXAudio2SourceVoice *iface, float *ratio)
{
	SOURCE;
	if (ratio) {
		EnterCriticalSection(&owner->lock);
		*ratio = self->ratio;
		LeaveCriticalSection(&owner->lock);
	}
}

/* A new rate of the same channels, for a voice with no buffers queued. */
HRESULT WINAPI source_set_rate(IXAudio2SourceVoice *iface, UINT32 rate)
{
	SOURCE;
	HRESULT result = S_OK;
	if (rate < XAUDIO2_MIN_SAMPLE_RATE || rate > XAUDIO2_MAX_SAMPLE_RATE)
		return E_INVALIDARG;
	EnterCriticalSection(&owner->lock);
	if (self->count)
		result = XAUDIO2_E_INVALID_CALL;
	else {
		self->rate = self->format.Format.nSamplesPerSec = rate;
		self->format.Format.nAvgBytesPerSec = rate * self->format.Format.nBlockAlign;
	}
	LeaveCriticalSection(&owner->lock);
	return result;
}
