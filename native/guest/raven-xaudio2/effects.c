/* SPDX-License-Identifier: MIT
 *
 * A voice's effect chain: XAPOs locked for 32-bit float frames at the rate the voice processes at, its own or for a source voice that of
 * its sends, each taking the channels the one before gives and
 * giving the channels its descriptor names, the last of which are the voice's output channels. Each processing pass runs them in order
 * after the voice's filter, in place where an effect allows it and keeps its channels, enabled or not as the program set them. The voice
 * holds a reference to each until it changes its chain or goes; a new chain must leave its output channels as they are.
 */
#include "xaudio2_private.h"

static void release_chain(effect *effects, UINT32 count)
{
	for (UINT32 index = 0; index < count; ++index) {
		IXAPO_UnlockForProcess(effects[index].xapo);
		if (effects[index].parameters)
			IXAPOParameters_Release(effects[index].parameters);
		IXAPO_Release(effects[index].xapo);
	}
	HeapFree(GetProcessHeap(), 0, effects);
}

/* Locks one effect for so many channels in and out at a rate, and learns whether it runs in place. */
static HRESULT lock_effect(effect *slot, const XAUDIO2_EFFECT_DESCRIPTOR *descriptor, UINT32 channels, UINT32 rate)
{
	XAPO_REGISTRATION_PROPERTIES *properties = NULL;
	if (!descriptor->pEffect || !descriptor->OutputChannels || descriptor->OutputChannels > XAUDIO2_MAX_AUDIO_CHANNELS ||
		(FAILED(IUnknown_QueryInterface(descriptor->pEffect, &IID_IXAPO, (void **)&slot->xapo)) &&
			FAILED(IUnknown_QueryInterface(descriptor->pEffect, &older_xapo, (void **)&slot->xapo))))
		return XAUDIO2_E_INVALID_CALL;
	HRESULT result = IXAPO_GetRegistrationProperties(slot->xapo, &properties);
	const UINT32 flags = SUCCEEDED(result) ? properties->Flags : 0;
	CoTaskMemFree(properties);
	slot->in_channels = channels;
	slot->out_channels = descriptor->OutputChannels;
	slot->in_place = channels == slot->out_channels && flags & (XAPO_FLAG_INPLACE_SUPPORTED | XAPO_FLAG_INPLACE_REQUIRED);
	slot->enabled = descriptor->InitialState;
	if (SUCCEEDED(result) && ((flags & XAPO_FLAG_CHANNELS_MUST_MATCH) || (flags & XAPO_FLAG_INPLACE_REQUIRED)) &&
		channels != slot->out_channels)
		result = XAUDIO2_E_INVALID_CALL;
	const UINT32 frames = (rate + XAUDIO2_QUANTUM_DENOMINATOR - 1) / XAUDIO2_QUANTUM_DENOMINATOR;
	const WAVEFORMATEX in = {WAVE_FORMAT_IEEE_FLOAT, (WORD)channels, rate, rate * channels * 4, (WORD)(channels * 4), 32, 0};
	const WAVEFORMATEX out = {WAVE_FORMAT_IEEE_FLOAT, (WORD)slot->out_channels, rate, rate * slot->out_channels * 4,
		(WORD)(slot->out_channels * 4), 32, 0};
	const XAPO_LOCKFORPROCESS_BUFFER_PARAMETERS lock_in = {&in, frames}, lock_out = {&out, frames};
	if (SUCCEEDED(result))
		result = IXAPO_LockForProcess(slot->xapo, 1, &lock_in, 1, &lock_out);
	if (FAILED(result)) {
		IXAPO_Release(slot->xapo);
		return result;
	}
	if (FAILED(IXAPO_QueryInterface(slot->xapo, &IID_IXAPOParameters, (void **)&slot->parameters)) &&
		FAILED(IXAPO_QueryInterface(slot->xapo, &older_xapo_parameters, (void **)&slot->parameters)))
		slot->parameters = NULL;
	return S_OK;
}

HRESULT effects_set(voice *self, const XAUDIO2_EFFECT_CHAIN *chain, UINT32 rate, BOOL creating)
{
	const UINT32 count = chain ? chain->EffectCount : 0;
	effect *made = NULL;
	UINT32 channels = self->channels, locked = 0;
	HRESULT result = count && !chain->pEffectDescriptors ? E_INVALIDARG : S_OK;
	if (SUCCEEDED(result) && count && !(made = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, count * sizeof *made)))
		result = E_OUTOFMEMORY;
	for (; SUCCEEDED(result) && locked < count; ++locked) {
		if (FAILED(result = lock_effect(made + locked, chain->pEffectDescriptors + locked, channels, rate)))
			break;
		channels = made[locked].out_channels;
	}
	if (SUCCEEDED(result) && ((!creating && channels != self->out_channels) || (self->kind == MASTERING_VOICE && channels != self->channels)))
		result = XAUDIO2_E_INVALID_CALL;
	if (FAILED(result)) {
		release_chain(made, locked);
		return result;
	}
	release_chain(self->effects, self->effect_count);
	self->effects = made;
	self->effect_count = count;
	self->out_channels = channels;
	return S_OK;
}

void effects_free(voice *self)
{
	release_chain(self->effects, self->effect_count);
	HeapFree(GetProcessHeap(), 0, self->effect_buffers[0]);
	HeapFree(GetProcessHeap(), 0, self->effect_buffers[1]);
}

float *effects_run(voice *self, float *frames, UINT32 count)
{
	UINT32 widest = self->channels;
	for (UINT32 index = 0; index < self->effect_count; ++index)
		widest = self->effects[index].out_channels > widest ? self->effects[index].out_channels : widest;
	if (self->effect_count && count * widest > self->effect_floats) {
		for (int each = 0; each < 2; ++each) {
			float *grown = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, count * widest * sizeof(float));
			if (!grown)
				return frames;
			HeapFree(GetProcessHeap(), 0, self->effect_buffers[each]);
			self->effect_buffers[each] = grown;
		}
		self->effect_floats = count * widest;
	}
	for (UINT32 index = 0; index < self->effect_count; ++index) {
		const effect *slot = self->effects + index;
		float *into = slot->in_place ? frames : frames == self->effect_buffers[0] ? self->effect_buffers[1] : self->effect_buffers[0];
		const XAPO_PROCESS_BUFFER_PARAMETERS in = {frames, XAPO_BUFFER_VALID, count};
		XAPO_PROCESS_BUFFER_PARAMETERS out = {into, XAPO_BUFFER_VALID, count};
		IXAPO_Process(slot->xapo, 1, &in, 1, &out, slot->enabled);
		if (out.BufferFlags == XAPO_BUFFER_SILENT)
			memset(into, 0, count * slot->out_channels * sizeof(float));
		frames = into;
	}
	return frames;
}

#define SELF voice *self = voice_from(iface); engine *owner = self->engine

HRESULT WINAPI effect_chain(IXAudio2Voice *iface, const XAUDIO2_EFFECT_CHAIN *chain)
{
	SELF;
	HRESULT result;
	EnterCriticalSection(&owner->lock);
	result = effects_set(self, chain, voice_processing_rate(self, NULL), FALSE);
	LeaveCriticalSection(&owner->lock);
	return result;
}

static HRESULT set_enabled(IXAudio2Voice *iface, UINT32 index, BOOL enabled)
{
	SELF;
	HRESULT result = S_OK;
	EnterCriticalSection(&owner->lock);
	if (index < self->effect_count)
		self->effects[index].enabled = enabled;
	else
		result = E_INVALIDARG;
	LeaveCriticalSection(&owner->lock);
	return result;
}

HRESULT WINAPI effect_enable(IXAudio2Voice *iface, UINT32 index, UINT32 operation_set) { return set_enabled(iface, index, TRUE); }
HRESULT WINAPI effect_disable(IXAudio2Voice *iface, UINT32 index, UINT32 operation_set) { return set_enabled(iface, index, FALSE); }

void WINAPI effect_state(IXAudio2Voice *iface, UINT32 index, BOOL *enabled)
{
	SELF;
	EnterCriticalSection(&owner->lock);
	if (enabled)
		*enabled = index < self->effect_count && self->effects[index].enabled;
	LeaveCriticalSection(&owner->lock);
}

/* The parameters of an effect that has IXAPOParameters, set and read under the engine's lock, so between processing passes. */
HRESULT WINAPI effect_set_parameters(IXAudio2Voice *iface, UINT32 index, const void *parameters, UINT32 size, UINT32 operation_set)
{
	SELF;
	HRESULT result = S_OK;
	EnterCriticalSection(&owner->lock);
	if (index >= self->effect_count || !parameters)
		result = E_INVALIDARG;
	else if (!self->effects[index].parameters)
		result = XAUDIO2_E_INVALID_CALL;
	else
		IXAPOParameters_SetParameters(self->effects[index].parameters, parameters, size);
	LeaveCriticalSection(&owner->lock);
	return result;
}

HRESULT WINAPI effect_get_parameters(IXAudio2Voice *iface, UINT32 index, void *parameters, UINT32 size)
{
	SELF;
	HRESULT result = S_OK;
	EnterCriticalSection(&owner->lock);
	if (index >= self->effect_count || !parameters)
		result = E_INVALIDARG;
	else if (!self->effects[index].parameters)
		result = XAUDIO2_E_INVALID_CALL;
	else
		IXAPOParameters_GetParameters(self->effects[index].parameters, parameters, size);
	LeaveCriticalSection(&owner->lock);
	return result;
}
