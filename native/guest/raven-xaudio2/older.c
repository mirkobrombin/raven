/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 *
 * XAudio2 2.0 to 2.7, as the DirectX redistributables had it: classes of COM in xaudio2_0.dll to xaudio2_7.dll, whose engine finds and
 * chooses devices itself and whose voices lack what came later. They are the engine and the voices of 2.9 behind the older methods.
 */
#define INITGUID
#include "xaudio2_private.h"
#include <mmdeviceapi.h>
#include <audioclient.h>
#include <functiondiscoverykeys_devpkey.h>

const GUID older_xapo = {0xa90bc001, 0xe897, 0xe897, {0x55, 0xe4, 0x9e, 0x47, 0x00, 0x00, 0x00, 0x00}};
const GUID older_xapo_parameters = {0xa90bc001, 0xe897, 0xe897, {0x55, 0xe4, 0x9e, 0x47, 0x00, 0x00, 0x00, 0x01}};

BOOL is_xapo(REFIID iid) { return IsEqualGUID(iid, &IID_IXAPO) || IsEqualGUID(iid, &older_xapo); }
BOOL is_xapo_parameters(REFIID iid) { return IsEqualGUID(iid, &IID_IXAPOParameters) || IsEqualGUID(iid, &older_xapo_parameters); }

/* ---- voices ---- */

/* The places of the methods of a source voice, which those of the other kinds begin with. */
enum {
	VOICE_DETAILS = 0,
	VOICE_OUTPUTS = 1,
	VOICE_OUTPUT_FILTERS = 10,
	VOICE_MATRIX = 17,
	SOURCE_SUBMIT = 21,
	SOURCE_STATE = 25,
	SOURCE_METHODS = 29,
	OUTPUT_FILTERS = 2,
};

/* Version 2.4 brought filters on what a voice sends, and with them another list of sends. */
#define HAS_SEND_FLAGS(version) ((version) >= 4)
/* Loops without end, which since 2.1 a byte counts. */
#define LOOPS_WITHOUT_END_FIRST ((UINT32)-1)

#pragma pack(push, 1)
typedef struct older_details {
	UINT32 flags, channels, rate;
} older_details;

typedef struct older_sends {
	UINT32 count;
	IXAudio2Voice **voices;
} older_sends;
#pragma pack(pop)

static void WINAPI older_get_details(IXAudio2Voice *iface, older_details *out)
{
	const voice *const self = voice_from(iface);
	out->flags = self->flags;
	out->channels = self->channels;
	out->rate = self->rate;
}

/* The sends of a list without flags, which the caller frees; NULL for none given. */
static HRESULT newer_sends(const older_sends *given, XAUDIO2_VOICE_SENDS *made, const XAUDIO2_VOICE_SENDS **out)
{
	*out = NULL;
	made->pSends = NULL;
	if (!given)
		return S_OK;
	made->SendCount = given->count;
	if (given->count && !(made->pSends = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, given->count * sizeof *made->pSends)))
		return E_OUTOFMEMORY;
	for (UINT32 index = 0; index < given->count; ++index)
		made->pSends[index].pOutputVoice = given->voices[index];
	*out = made;
	return S_OK;
}

static HRESULT WINAPI older_outputs(IXAudio2Voice *iface, const older_sends *given)
{
	engine *const owner = voice_from(iface)->engine;
	XAUDIO2_VOICE_SENDS made;
	const XAUDIO2_VOICE_SENDS *sends;
	HRESULT result = newer_sends(given, &made, &sends);
	if (SUCCEEDED(result)) {
		EnterCriticalSection(&owner->lock);
		result = voice_set_outputs(voice_from(iface), sends);
		LeaveCriticalSection(&owner->lock);
	}
	HeapFree(GetProcessHeap(), 0, made.pSends);
	return result;
}

static void WINAPI older_state(IXAudio2SourceVoice *iface, XAUDIO2_VOICE_STATE *state) { source_state(iface, state, 0); }
