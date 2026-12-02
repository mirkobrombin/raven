/* SPDX-License-Identifier: MIT
 *
 * What every voice has: its details, the voices it sends to and their matrices, its volumes and its filter. A voice sends to the mastering
 * voice unless it is given its sends; where it has no matrix of its own, a mono voice sends to the front left and right speakers at full
 * scale and every other channel to the same speaker, or the nearest one there is, as XAudio2's default channel mapping describes.
 */
#include "xaudio2_private.h"

DWORD default_mask(UINT32 channels)
{
	enum {
		STEREO = SPEAKER_FRONT_LEFT | SPEAKER_FRONT_RIGHT,
		QUAD = STEREO | SPEAKER_BACK_LEFT | SPEAKER_BACK_RIGHT,
		FIVE_ONE = QUAD | SPEAKER_FRONT_CENTER | SPEAKER_LOW_FREQUENCY,
	};
	static const DWORD masks[] = {0, SPEAKER_FRONT_CENTER, STEREO, STEREO | SPEAKER_LOW_FREQUENCY, QUAD, QUAD | SPEAKER_LOW_FREQUENCY,
		FIVE_ONE, FIVE_ONE | SPEAKER_BACK_CENTER, FIVE_ONE | SPEAKER_SIDE_LEFT | SPEAKER_SIDE_RIGHT};
	return channels < ARRAYSIZE(masks) ? masks[channels] : 0;
}

/* The place of a speaker among the channels of a mask, or -1. */
static int speaker_channel(DWORD mask, DWORD speaker)
{
	if (!(mask & speaker))
		return -1;
	int index = 0;
	for (DWORD bit = 1; bit < speaker; bit <<= 1)
		index += (mask & bit) != 0;
	return index;
}

/* The nearest speakers on the left and the right side for a speaker the destination lacks: the side ones fold to the front of their side,
 * the centre ones to both fronts, and the LFE has none. */
static void nearest(DWORD speaker, DWORD *left, DWORD *right)
{
	static const DWORD lefts = SPEAKER_FRONT_LEFT | SPEAKER_BACK_LEFT | SPEAKER_FRONT_LEFT_OF_CENTER | SPEAKER_SIDE_LEFT |
		SPEAKER_TOP_FRONT_LEFT | SPEAKER_TOP_BACK_LEFT;
	static const DWORD rights = SPEAKER_FRONT_RIGHT | SPEAKER_BACK_RIGHT | SPEAKER_FRONT_RIGHT_OF_CENTER | SPEAKER_SIDE_RIGHT |
		SPEAKER_TOP_FRONT_RIGHT | SPEAKER_TOP_BACK_RIGHT;
	*left = speaker & (lefts | ~(lefts | rights | SPEAKER_LOW_FREQUENCY)) ? SPEAKER_FRONT_LEFT : 0;
	*right = speaker & (rights | ~(lefts | rights | SPEAKER_LOW_FREQUENCY)) ? SPEAKER_FRONT_RIGHT : 0;
}

static void default_matrix(const voice *from, const voice *to, float *matrix)
{
	const UINT32 sources = from->out_channels, targets = to->channels;
	memset(matrix, 0, sources * targets * sizeof *matrix);
	for (UINT32 source = 0; source < sources; ++source) {
		DWORD speaker = 0, left, right;
		for (DWORD bit = 1, seen = 0; bit && !speaker; bit <<= 1)
			if ((from->mask & bit) && seen++ == source)
				speaker = bit;
		if (targets == 1) {
			matrix[source] = 1;
			continue;
		}
		const int same = sources == 1 ? -1 : speaker_channel(to->mask, speaker);
		if (same >= 0) {
			matrix[same * sources + source] = 1;
			continue;
		}
		if (sources == 1)
			left = SPEAKER_FRONT_LEFT, right = SPEAKER_FRONT_RIGHT;
		else if (!speaker)
			left = right = 0;
		else
			nearest(speaker, &left, &right);
		const int at_left = speaker_channel(to->mask, left), at_right = speaker_channel(to->mask, right);
		if (at_left >= 0)
			matrix[at_left * sources + source] = 1;
		if (at_right >= 0)
			matrix[at_right * sources + source] = 1;
		if (at_left < 0 && at_right < 0 && source < targets && speaker != SPEAKER_LOW_FREQUENCY)
			matrix[source * sources + source] = 1;
	}
}

static BOOL sends_to(const voice *from, const voice *to)
{
	for (UINT32 index = 0; index < from->sends; ++index)
		if (from->outputs[index].target == to)
			return TRUE;
	return FALSE;
}

/* The sends a voice is given: each to a submix voice of a later stage or to the mastering voice, all of one rate; none given means the
 * mastering voice, and an empty list means none. */
HRESULT voice_set_outputs(voice *self, const XAUDIO2_VOICE_SENDS *sends)
{
	engine *owner = self->engine;
	XAUDIO2_SEND_DESCRIPTOR master = {0, &owner->mastering->iface.voice};
	const XAUDIO2_VOICE_SENDS fallback = {1, &master};
	if (self->kind == MASTERING_VOICE)
		return sends && sends->SendCount ? XAUDIO2_E_INVALID_CALL : S_OK;
	if (!sends)
		sends = &fallback;
	if (sends->SendCount && !sends->pSends)
		return E_INVALIDARG;
	for (UINT32 index = 0; index < sends->SendCount; ++index) {
		const voice *target = sends->pSends[index].pOutputVoice ? voice_from(sends->pSends[index].pOutputVoice) : NULL;
		if (!target || target == self || target->kind == SOURCE_VOICE || (self->kind == SUBMIX_VOICE && target->kind == SUBMIX_VOICE &&
			target->stage <= self->stage) || target->rate != voice_from(sends->pSends[0].pOutputVoice)->rate)
			return XAUDIO2_E_INVALID_CALL;
	}
	send *made = NULL;
	if (sends->SendCount && !(made = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sends->SendCount * sizeof *made)))
		return E_OUTOFMEMORY;
	for (UINT32 index = 0; index < sends->SendCount; ++index) {
		voice *target = voice_from(sends->pSends[index].pOutputVoice);
		made[index].target = target;
		made[index].matrix = HeapAlloc(GetProcessHeap(), 0, self->out_channels * target->channels * sizeof(float));
		if (!made[index].matrix) {
			while (index--)
				HeapFree(GetProcessHeap(), 0, made[index].matrix);
			HeapFree(GetProcessHeap(), 0, made);
			return E_OUTOFMEMORY;
		}
		default_matrix(self, target, made[index].matrix);
	}
	for (UINT32 index = 0; index < self->sends; ++index)
		HeapFree(GetProcessHeap(), 0, self->outputs[index].matrix);
	HeapFree(GetProcessHeap(), 0, self->outputs);
	self->outputs = made;
	self->sends = sends->SendCount;
	return S_OK;
}

static send *send_for(voice *self, IXAudio2Voice *target)
{
	if (!target)
		return self->sends == 1 ? self->outputs : NULL;
	for (UINT32 index = 0; index < self->sends; ++index)
		if (&self->outputs[index].target->iface.voice == target)
			return self->outputs + index;
	return NULL;
}

#define SELF voice *self = voice_from(iface); engine *owner = self->engine
#define LOCKED(statement) do { EnterCriticalSection(&owner->lock); statement; LeaveCriticalSection(&owner->lock); } while (0)

static void WINAPI voice_details(IXAudio2Voice *iface, XAUDIO2_VOICE_DETAILS *out)
{
	voice *self = voice_from(iface);
	out->CreationFlags = self->flags;
	out->ActiveFlags = self->flags;
	out->InputChannels = self->channels;
	out->InputSampleRate = self->rate;
}

static HRESULT WINAPI voice_outputs(IXAudio2Voice *iface, const XAUDIO2_VOICE_SENDS *sends)
{
	SELF;
	HRESULT result;
	LOCKED(result = voice_set_outputs(self, sends));
	return result;
}

static HRESULT WINAPI voice_effects(IXAudio2Voice *iface, const XAUDIO2_EFFECT_CHAIN *chain)
{
	return chain && chain->EffectCount ? E_NOTIMPL : S_OK;
}

static HRESULT WINAPI voice_enable(IXAudio2Voice *iface, UINT32 index, UINT32 operation_set) { return E_INVALIDARG; }
static HRESULT WINAPI voice_disable(IXAudio2Voice *iface, UINT32 index, UINT32 operation_set) { return E_INVALIDARG; }
static void WINAPI voice_effect_state(IXAudio2Voice *iface, UINT32 index, BOOL *enabled) { if (enabled) *enabled = FALSE; }

static HRESULT WINAPI voice_set_effect(IXAudio2Voice *iface, UINT32 index, const void *parameters, UINT32 size, UINT32 operation_set)
{
	return E_INVALIDARG;
}

static HRESULT WINAPI voice_get_effect(IXAudio2Voice *iface, UINT32 index, void *parameters, UINT32 size) { return E_INVALIDARG; }

/* The filter of a voice made without XAUDIO2_VOICE_USEFILTER cannot be set, and reads as the default one. */
static HRESULT WINAPI voice_set_filter(IXAudio2Voice *iface, const XAUDIO2_FILTER_PARAMETERS *parameters, UINT32 operation_set)
{
	SELF;
	if (!(self->flags & XAUDIO2_VOICE_USEFILTER) || !parameters || parameters->Type > NotchFilter ||
		parameters->Frequency < 0 || parameters->Frequency > XAUDIO2_MAX_FILTER_FREQUENCY || parameters->OneOverQ <= 0 ||
		parameters->OneOverQ > XAUDIO2_MAX_FILTER_ONEOVERQ)
		return XAUDIO2_E_INVALID_CALL;
	LOCKED(self->filter = *parameters);
	return S_OK;
}

static void WINAPI voice_get_filter(IXAudio2Voice *iface, XAUDIO2_FILTER_PARAMETERS *out)
{
	SELF;
	if (out)
		LOCKED(*out = self->filter);
}

/* Filters on a send are not available; the send keeps the default filter, which passes everything. */
static HRESULT WINAPI voice_set_output_filter(IXAudio2Voice *iface, IXAudio2Voice *target, const XAUDIO2_FILTER_PARAMETERS *parameters,
	UINT32 operation_set)
{
	return XAUDIO2_E_INVALID_CALL;
}

static void WINAPI voice_get_output_filter(IXAudio2Voice *iface, IXAudio2Voice *target, XAUDIO2_FILTER_PARAMETERS *out)
{
	const XAUDIO2_FILTER_PARAMETERS passing = {LowPassFilter, XAUDIO2_MAX_FILTER_FREQUENCY, XAUDIO2_DEFAULT_FILTER_ONEOVERQ};
	if (out)
		*out = passing;
}

static HRESULT WINAPI voice_set_volume(IXAudio2Voice *iface, float volume, UINT32 operation_set)
{
	SELF;
	if (volume != volume || volume < -XAUDIO2_MAX_VOLUME_LEVEL || volume > XAUDIO2_MAX_VOLUME_LEVEL)
		return E_INVALIDARG;
	LOCKED(self->volume = volume);
	return S_OK;
}

static void WINAPI voice_get_volume(IXAudio2Voice *iface, float *out)
{
	SELF;
	if (out)
		LOCKED(*out = self->volume);
}

static HRESULT WINAPI voice_set_channels(IXAudio2Voice *iface, UINT32 channels, const float *volumes, UINT32 operation_set)
{
	SELF;
	if (channels != self->out_channels || !volumes)
		return E_INVALIDARG;
	for (UINT32 index = 0; index < channels; ++index)
		if (volumes[index] != volumes[index] || volumes[index] < -XAUDIO2_MAX_VOLUME_LEVEL || volumes[index] > XAUDIO2_MAX_VOLUME_LEVEL)
			return E_INVALIDARG;
	LOCKED(memcpy(self->channel_volumes, volumes, channels * sizeof *volumes));
	return S_OK;
}

static void WINAPI voice_get_channels(IXAudio2Voice *iface, UINT32 channels, float *out)
{
	SELF;
	if (out && channels == self->out_channels)
		LOCKED(memcpy(out, self->channel_volumes, channels * sizeof *out));
}

static HRESULT WINAPI voice_set_matrix(IXAudio2Voice *iface, IXAudio2Voice *target, UINT32 sources, UINT32 targets, const float *matrix,
	UINT32 operation_set)
{
	SELF;
	HRESULT result = S_OK;
	if (!matrix)
		return E_INVALIDARG;
	EnterCriticalSection(&owner->lock);
	send *found = send_for(self, target);
	if (!found || sources != self->out_channels || targets != found->target->channels)
		result = E_INVALIDARG;
	else
		memcpy(found->matrix, matrix, sources * targets * sizeof *matrix);
	LeaveCriticalSection(&owner->lock);
	return result;
}

static void WINAPI voice_get_matrix(IXAudio2Voice *iface, IXAudio2Voice *target, UINT32 sources, UINT32 targets, float *matrix)
{
	SELF;
	EnterCriticalSection(&owner->lock);
	const send *found = send_for(self, target);
	if (found && matrix && sources == self->out_channels && targets == found->target->channels)
		memcpy(matrix, found->matrix, sources * targets * sizeof *matrix);
	LeaveCriticalSection(&owner->lock);
}

/* A voice that others still send to stays, as XAudio2 refuses to destroy it; the mastering voice takes the engine's stream with it. */
static void WINAPI voice_destroy(IXAudio2Voice *iface)
{
	SELF;
	EnterCriticalSection(&owner->lock);
	BOOL used = FALSE;
	for (const voice *each = owner->voices; each && !used; each = each->next)
		used = each != self && sends_to(each, self);
	if (used)
		OutputDebugStringA("raven-xaudio2: a voice that others send to is not destroyed\n");
	else {
		if (self == owner->mastering) {
			LeaveCriticalSection(&owner->lock);
			stream_close(owner);
			EnterCriticalSection(&owner->lock);
			owner->mastering = NULL;
		}
		voice_free(self);
	}
	LeaveCriticalSection(&owner->lock);
}

static HRESULT WINAPI mastering_mask(IXAudio2MasteringVoice *iface, DWORD *out)
{
	if (!out)
		return E_INVALIDARG;
	*out = voice_from(iface)->mask;
	return S_OK;
}

#define VOICE_METHODS (void *)voice_details, (void *)voice_outputs, (void *)voice_effects, (void *)voice_enable, (void *)voice_disable, \
	(void *)voice_effect_state, (void *)voice_set_effect, (void *)voice_get_effect, (void *)voice_set_filter, (void *)voice_get_filter, \
	(void *)voice_set_output_filter, (void *)voice_get_output_filter, (void *)voice_set_volume, (void *)voice_get_volume, \
	(void *)voice_set_channels, (void *)voice_get_channels, (void *)voice_set_matrix, (void *)voice_get_matrix, (void *)voice_destroy

static const IXAudio2SubmixVoiceVtbl submix_vtbl = {VOICE_METHODS};
static const IXAudio2MasteringVoiceVtbl mastering_vtbl = {VOICE_METHODS, mastering_mask};
const IXAudio2SourceVoiceVtbl source_voice_vtbl = {VOICE_METHODS, source_start, source_stop, source_submit, source_flush,
	source_discontinuity, source_exit_loop, source_state, source_set_ratio, source_get_ratio, source_set_rate};

UINT32 voice_processing_rate(const voice *self, const XAUDIO2_VOICE_SENDS *sends)
{
	if (self->kind != SOURCE_VOICE)
		return self->rate;
	if (sends && sends->SendCount && sends->pSends && sends->pSends[0].pOutputVoice)
		return voice_from(sends->pSends[0].pOutputVoice)->rate;
	return self->sends ? self->outputs[0].target->rate : self->engine->mastering->rate;
}

HRESULT voice_create(engine *owner, enum voice_kind kind, UINT32 channels, UINT32 rate, DWORD mask, UINT32 flags, UINT32 stage,
	const XAUDIO2_VOICE_SENDS *sends, const XAUDIO2_EFFECT_CHAIN *effects, voice **out)
{
	static const XAUDIO2_FILTER_PARAMETERS passing = {LowPassFilter, XAUDIO2_MAX_FILTER_FREQUENCY, XAUDIO2_DEFAULT_FILTER_ONEOVERQ};
	if (!channels || channels > XAUDIO2_MAX_AUDIO_CHANNELS || rate < XAUDIO2_MIN_SAMPLE_RATE || rate > XAUDIO2_MAX_SAMPLE_RATE)
		return E_INVALIDARG;
	voice *self = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof *self);
	if (!self)
		return E_OUTOFMEMORY;
	self->iface.voice.lpVtbl = kind == SOURCE_VOICE ? (void *)&source_voice_vtbl : kind == SUBMIX_VOICE ? (void *)&submix_vtbl :
		(void *)&mastering_vtbl;
	self->kind = kind;
	self->engine = owner;
	self->channels = self->out_channels = channels;
	self->rate = rate;
	self->flags = flags;
	self->stage = stage;
	self->mask = mask ? mask : default_mask(channels);
	self->volume = 1;
	self->filter = passing;
	/* The frames of one quantum at this voice's rate. */
	self->input_frames = (rate + XAUDIO2_QUANTUM_DENOMINATOR - 1) / XAUDIO2_QUANTUM_DENOMINATOR;
	HRESULT result = effects_set(self, effects, voice_processing_rate(self, sends), TRUE);
	if (FAILED(result)) {
		HeapFree(GetProcessHeap(), 0, self);
		return result;
	}
	self->channel_volumes = HeapAlloc(GetProcessHeap(), 0, self->out_channels * sizeof(float));
	self->filter_state = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, channels * 2 * sizeof(float));
	self->last = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, channels * 2 * sizeof(float));
	self->input = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, channels * self->input_frames * sizeof(float));
	result = self->channel_volumes && self->filter_state && self->last && self->input ? S_OK : E_OUTOFMEMORY;
	if (SUCCEEDED(result)) {
		for (UINT32 index = 0; index < self->out_channels; ++index)
			self->channel_volumes[index] = 1;
		self->next = owner->voices;
		owner->voices = self;
		if (kind != MASTERING_VOICE && FAILED(result = voice_set_outputs(self, sends)))
			voice_free(self);
	} else
		voice_free(self);
	if (SUCCEEDED(result))
		*out = self;
	return result;
}

void voice_free(voice *self)
{
	for (voice **link = &self->engine->voices; *link; link = &(*link)->next)
		if (*link == self) {
			*link = self->next;
			break;
		}
	for (UINT32 index = 0; index < self->sends; ++index)
		HeapFree(GetProcessHeap(), 0, self->outputs[index].matrix);
	HeapFree(GetProcessHeap(), 0, self->outputs);
	effects_free(self);
	HeapFree(GetProcessHeap(), 0, self->channel_volumes);
	HeapFree(GetProcessHeap(), 0, self->filter_state);
	HeapFree(GetProcessHeap(), 0, self->last);
	HeapFree(GetProcessHeap(), 0, self->input);
	HeapFree(GetProcessHeap(), 0, self);
}
