/* SPDX-License-Identifier: MIT
 *
 * A source voice: its format, the queue of the buffers it plays in order, at most XAUDIO2_MAX_QUEUED_BUFFERS of them counting the one it
 * plays, and its frequency ratio. Start and Stop take effect at the next processing pass; FlushSourceBuffers removes the buffers that
 * wait, and the one playing too when the voice is stopped, and their OnBufferEnd comes in that pass.
 */
#include "xaudio2_private.h"
#include "../raven-audio/samples.h"

/* ADPCMWAVEFORMAT: the samples of a channel in each block, then the number of coefficient pairs and the pairs. */
typedef struct adpcm_header {
	WAVEFORMATEX format;
	WORD samples_per_block, coefficient_count;
	short coefficients[][2];
} adpcm_header;

/* Microsoft ADPCM as XAudio2 plays it: one or two channels of 4-bit samples, blocks of 32 to 512 samples a channel, each block a
 * header of seven bytes a channel and then the samples after its first two. */
static HRESULT adpcm_format(const WAVEFORMATEX *format)
{
	const adpcm_header *adpcm = (const adpcm_header *)format;
	const UINT32 block = adpcm->samples_per_block;
	if (format->nChannels < 1 || format->nChannels > 2 || format->wBitsPerSample != 4 || format->cbSize < 4 ||
		adpcm->coefficient_count < 7 || adpcm->coefficient_count > ADPCM_MAX_COEFFICIENTS ||
		format->cbSize < 4 + 4 * adpcm->coefficient_count)
		return E_INVALIDARG;
	if ((block != 32 && block != 64 && block != 128 && block != 256 && block != 512) ||
		format->nBlockAlign != format->nChannels * (7 + (block - 2) / 2) ||
		format->nSamplesPerSec < XAUDIO2_MIN_SAMPLE_RATE || format->nSamplesPerSec > XAUDIO2_MAX_SAMPLE_RATE)
		return E_INVALIDARG;
	return S_OK;
}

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
	if (tag == WAVE_FORMAT_ADPCM && format->wFormatTag == WAVE_FORMAT_ADPCM)
		return adpcm_format(format);
	if ((tag == WAVE_FORMAT_WMAUDIO2 || tag == WAVE_FORMAT_WMAUDIO3) && format->wFormatTag == tag) {
		if (!format->nChannels || format->nChannels > 8 || !format->nBlockAlign || format->cbSize > 22 ||
			format->nSamplesPerSec < XAUDIO2_MIN_SAMPLE_RATE || format->nSamplesPerSec > XAUDIO2_MAX_SAMPLE_RATE)
			return E_INVALIDARG;
		if (RavenWmaDecode(format, NULL, 0, NULL, 0))
			return S_OK;
		OutputDebugStringA("raven-xaudio2: the host has no WMA decoder (GStreamer's libav plugin)\n");
		return E_NOTIMPL;
	}
	if (tag == WAVE_FORMAT_ADPCM || tag == WAVE_FORMAT_WMAUDIO2 || tag == WAVE_FORMAT_WMAUDIO3)
		return E_INVALIDARG;
	if (!(tag == WAVE_FORMAT_PCM && (bits == 8 || bits == 16 || bits == 24 || bits == 32)) && !(tag == WAVE_FORMAT_IEEE_FLOAT && bits == 32))
		return E_INVALIDARG;
	if (!format->nChannels || format->nChannels > XAUDIO2_MAX_AUDIO_CHANNELS || format->nBlockAlign != format->nChannels * bits / 8 ||
		format->nSamplesPerSec < XAUDIO2_MIN_SAMPLE_RATE || format->nSamplesPerSec > XAUDIO2_MAX_SAMPLE_RATE)
		return E_INVALIDARG;
	return S_OK;
}

void source_take_format(voice *self, const WAVEFORMATEX *format)
{
	self->wma = format->wFormatTag == WAVE_FORMAT_WMAUDIO2 || format->wFormatTag == WAVE_FORMAT_WMAUDIO3;
	/* xWMA keeps its codec data, which fits where an extensible format has its own. */
	const size_t size = format->wFormatTag == WAVE_FORMAT_EXTENSIBLE ? sizeof(WAVEFORMATEXTENSIBLE) : sizeof(WAVEFORMATEX) +
		(self->wma ? format->cbSize : 0);
	memcpy(&self->format, format, size);
	self->format.Format.cbSize = (WORD)(size - sizeof(WAVEFORMATEX));
	self->sample_bytes = self->wma ? 4 : format->wBitsPerSample / 8;
	self->frame_bytes = self->wma ? format->nChannels * 4 : format->nBlockAlign;
	self->block_frames = 0;
	self->decoded_from = NULL;
	if (format->wFormatTag == WAVE_FORMAT_ADPCM) {
		const adpcm_header *adpcm = (const adpcm_header *)format;
		self->block_frames = adpcm->samples_per_block;
		self->coefficient_count = adpcm->coefficient_count;
		memcpy(self->coefficients, adpcm->coefficients, adpcm->coefficient_count * sizeof *adpcm->coefficients);
		self->sample_bytes = 2;
	}
	self->is_float = self->wma || format->wFormatTag == WAVE_FORMAT_IEEE_FLOAT ||
		(format->wFormatTag == WAVE_FORMAT_EXTENSIBLE && ((const WAVEFORMATEXTENSIBLE *)format)->SubFormat.Data1 == WAVE_FORMAT_IEEE_FLOAT);
}

UINT32 source_frames(const voice *self, const XAUDIO2_BUFFER *buffer)
{
	const UINT32 blocks = buffer->AudioBytes / self->frame_bytes;
	return self->block_frames ? blocks * self->block_frames : blocks;
}

UINT64 source_bytes(const voice *self, UINT64 frames)
{
	if (self->block_frames)
		frames = (frames + self->block_frames - 1) / self->block_frames;
	return frames * self->frame_bytes;
}

/* A block of Microsoft ADPCM into 16-bit samples, its channels interleaved: each channel's header gives its coefficient pair, its step
 * and its first two samples, the older first, and each 4-bit sample after them moves on from the two before it by a multiple of the
 * step, which grows or shrinks with the size of that sample. */
static void decode_block(voice *self, const BYTE *block)
{
	static const int adaptation[16] = {230, 230, 230, 230, 307, 409, 512, 614, 768, 614, 512, 409, 307, 230, 230, 230};
	const UINT32 channels = self->channels;
	int first[2], second[2], step[2], pair[2];
	for (UINT32 channel = 0; channel < channels; ++channel) {
		pair[channel] = block[channel] < self->coefficient_count ? block[channel] : 0;
		step[channel] = (short)(block[channels + channel * 2] | block[channels + channel * 2 + 1] << 8);
		first[channel] = (short)(block[channels * 3 + channel * 2] | block[channels * 3 + channel * 2 + 1] << 8);
		second[channel] = (short)(block[channels * 5 + channel * 2] | block[channels * 5 + channel * 2 + 1] << 8);
		self->decoded[channel] = (short)second[channel];
		self->decoded[channels + channel] = (short)first[channel];
	}
	const BYTE *nibbles = block + channels * 7;
	for (UINT32 at = 2 * channels; at < self->block_frames * channels; ++at) {
		const UINT32 index = at - 2 * channels, channel = at % channels;
		const int code = index & 1 ? nibbles[index / 2] & 0xf : nibbles[index / 2] >> 4;
		const int predicted = (first[channel] * self->coefficients[pair[channel]][0] + second[channel] * self->coefficients[pair[channel]][1]) / 256;
		int sample = predicted + (code >= 8 ? code - 16 : code) * step[channel];
		sample = sample < -32768 ? -32768 : sample > 32767 ? 32767 : sample;
		second[channel] = first[channel];
		first[channel] = sample;
		self->decoded[at] = (short)sample;
		step[channel] = adaptation[code] * step[channel] / 256;
		if (step[channel] < 16)
			step[channel] = 16;
	}
}

void source_frame(voice *self, const BYTE *data, UINT32 index, float *out)
{
	if (!self->block_frames) {
		const BYTE *at = data + (SIZE_T)index * self->frame_bytes;
		for (UINT32 channel = 0; channel < self->channels; ++channel)
			out[channel] = sample_of(at + channel * self->sample_bytes, self->sample_bytes, self->is_float);
		return;
	}
	const BYTE *block = data + (SIZE_T)(index / self->block_frames) * self->frame_bytes;
	if (block != self->decoded_from) {
		decode_block(self, block);
		self->decoded_from = block;
	}
	for (UINT32 channel = 0; channel < self->channels; ++channel)
		out[channel] = self->decoded[index % self->block_frames * self->channels + channel] / 32768.0f;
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

/* xWMA: the buffer's packets, with the decoded bytes after each that XAUDIO2_BUFFER_WMA gives, decoded on the host into floats the
 * voice owns. The copy of the buffer points at them, so its play and loop regions count frames of the decoded stream. */
static HRESULT decode_wma(voice *self, const XAUDIO2_BUFFER *buffer, const XAUDIO2_BUFFER_WMA *wma, XAUDIO2_BUFFER *copy, float **decoded)
{
	const UINT32 block = self->format.Format.nBlockAlign, channels = self->format.Format.nChannels;
	if (!wma || !wma->pDecodedPacketCumulativeBytes || buffer->AudioBytes % block || wma->PacketCount != buffer->AudioBytes / block)
		return XAUDIO2_E_INVALID_CALL;
	for (UINT32 index = 1; index < wma->PacketCount; ++index)
		if (wma->pDecodedPacketCumulativeBytes[index] < wma->pDecodedPacketCumulativeBytes[index - 1])
			return XAUDIO2_E_INVALID_CALL;
	const UINT32 frames = wma->pDecodedPacketCumulativeBytes[wma->PacketCount - 1] / (2 * channels);
	if (!frames)
		return XAUDIO2_E_INVALID_CALL;
	if (!(*decoded = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, (SIZE_T)frames * channels * sizeof(float))))
		return E_OUTOFMEMORY;
	if (!RavenWmaDecode(&self->format.Format, buffer->pAudioData, buffer->AudioBytes, *decoded, frames))
		OutputDebugStringA("raven-xaudio2: the host decoded nothing of an xWMA buffer\n");
	*copy = *buffer;
	copy->pAudioData = (const BYTE *)*decoded;
	copy->AudioBytes = frames * self->frame_bytes;
	return S_OK;
}

/* Whether the voice can play the buffer as it asks: whole frames, and play and loop regions inside them. */
static BOOL buffer_valid(const voice *self, const XAUDIO2_BUFFER *buffer)
{
	const UINT32 frames = source_frames(self, buffer);
	const UINT32 end = buffer->PlayLength ? buffer->PlayBegin + buffer->PlayLength : frames;
	const UINT32 loop_end = buffer->LoopLength ? buffer->LoopBegin + buffer->LoopLength : end;
	if (buffer->AudioBytes % self->frame_bytes || buffer->PlayBegin >= frames || end > frames || end < buffer->PlayBegin)
		return FALSE;
	if (buffer->LoopCount && (buffer->LoopCount > XAUDIO2_MAX_LOOP_COUNT && buffer->LoopCount != XAUDIO2_LOOP_INFINITE))
		return FALSE;
	return !buffer->LoopCount || (buffer->LoopBegin < end && loop_end <= end && loop_end > buffer->PlayBegin);
}

HRESULT WINAPI source_submit(IXAudio2SourceVoice *iface, const XAUDIO2_BUFFER *buffer, const XAUDIO2_BUFFER_WMA *wma)
{
	SOURCE;
	XAUDIO2_BUFFER decoded_buffer;
	float *decoded = NULL;
	if (!buffer || !buffer->AudioBytes || !buffer->pAudioData || buffer->AudioBytes > XAUDIO2_MAX_BUFFER_BYTES ||
		buffer->Flags & ~XAUDIO2_END_OF_STREAM)
		return XAUDIO2_E_INVALID_CALL;
	if (self->wma) {
		const HRESULT decoding = decode_wma(self, buffer, wma, &decoded_buffer, &decoded);
		if (FAILED(decoding))
			return decoding;
		buffer = &decoded_buffer;
	}
	HRESULT result = buffer_valid(self, buffer) ? S_OK : XAUDIO2_E_INVALID_CALL;
	EnterCriticalSection(&owner->lock);
	if (SUCCEEDED(result) && self->count == XAUDIO2_MAX_QUEUED_BUFFERS)
		result = XAUDIO2_E_INVALID_CALL;
	else if (SUCCEEDED(result)) {
		queued *slot = self->queue + (self->head + self->count++) % XAUDIO2_MAX_QUEUED_BUFFERS;
		slot->buffer = *buffer;
		slot->decoded = decoded;
		slot->loops_left = buffer->LoopCount;
		slot->cursor = buffer->PlayBegin;
		slot->started = FALSE;
	}
	LeaveCriticalSection(&owner->lock);
	if (FAILED(result))
		HeapFree(GetProcessHeap(), 0, decoded);
	return result;
}

HRESULT WINAPI source_flush(IXAudio2SourceVoice *iface)
{
	SOURCE;
	EnterCriticalSection(&owner->lock);
	const UINT32 keep = self->started && self->count && self->queue[self->head].started;
	while (self->count > keep) {
		const queued *last = self->queue + (self->head + --self->count) % XAUDIO2_MAX_QUEUED_BUFFERS;
		HeapFree(GetProcessHeap(), 0, last->decoded);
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
