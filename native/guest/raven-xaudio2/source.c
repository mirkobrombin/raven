/* SPDX-License-Identifier: MIT
 *
 * A source voice: its format, the queue of the buffers it plays in order, at most XAUDIO2_MAX_QUEUED_BUFFERS of them counting the one it
 * plays, and its frequency ratio. Start and Stop take effect at the next processing pass; FlushSourceBuffers removes the buffers that
 * wait, and the one playing too when the voice is stopped, and their OnBufferEnd comes in that pass.
 */
#include "xaudio2_private.h"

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
