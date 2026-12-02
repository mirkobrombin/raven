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
		FAILED(IUnknown_QueryInterface(descriptor->pEffect, &IID_IXAPO, (void **)&slot->xapo)))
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
	if (FAILED(IXAPO_QueryInterface(slot->xapo, &IID_IXAPOParameters, (void **)&slot->parameters)))
		slot->parameters = NULL;
	return S_OK;
}
