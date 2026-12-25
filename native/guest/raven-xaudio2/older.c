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

static HRESULT WINAPI first_submit(IXAudio2SourceVoice *iface, const XAUDIO2_BUFFER *buffer, const XAUDIO2_BUFFER_WMA *wma)
{
	XAUDIO2_BUFFER counted;
	if (!buffer)
		return E_INVALIDARG;
	counted = *buffer;
	if (counted.LoopCount > XAUDIO2_MAX_LOOP_COUNT)
		counted.LoopCount = counted.LoopCount == LOOPS_WITHOUT_END_FIRST ? XAUDIO2_LOOP_INFINITE : XAUDIO2_MAX_LOOP_COUNT;
	return source_submit(iface, &counted, wma);
}

static HRESULT WINAPI first_get_matrix(IXAudio2Voice *iface, IXAudio2Voice *target, UINT32 sources, UINT32 targets, float *matrix)
{
	source_voice_vtbl.GetOutputMatrix((IXAudio2SourceVoice *)iface, target, sources, targets, matrix);
	return S_OK;
}

/* The methods of the voices of 2.0, of 2.1 to 2.3 and of 2.4 to 2.7, made from those of 2.9 when the first engine is. */
static const void *voice_tables[3][SOURCE_METHODS];

static UINT32 table_of(UINT32 version) { return HAS_SEND_FLAGS(version) ? 2 : version ? 1 : 0; }
const void *older_voice(enum voice_kind kind, UINT32 version) { return voice_tables[table_of(version)]; }

static void make_voice_tables(void)
{
	const void *methods[SOURCE_METHODS];
	memcpy(methods, &source_voice_vtbl, sizeof methods);
	methods[VOICE_DETAILS] = older_get_details;
	methods[SOURCE_STATE] = older_state;
	memcpy(voice_tables[2], methods, sizeof methods);
	methods[VOICE_OUTPUTS] = older_outputs;
	for (UINT32 table = 0; table < 2; ++table) {
		if (!table) {
			methods[VOICE_MATRIX] = first_get_matrix;
			methods[SOURCE_SUBMIT] = first_submit;
		} else {
			methods[VOICE_MATRIX] = ((const void *const *)&source_voice_vtbl)[VOICE_MATRIX];
			methods[SOURCE_SUBMIT] = source_submit;
		}
		memcpy(voice_tables[table], methods, VOICE_OUTPUT_FILTERS * sizeof *methods);
		memcpy(voice_tables[table] + VOICE_OUTPUT_FILTERS, methods + VOICE_OUTPUT_FILTERS + OUTPUT_FILTERS,
			(SOURCE_METHODS - VOICE_OUTPUT_FILTERS - OUTPUT_FILTERS) * sizeof *methods);
	}
}

/* ---- the engine ---- */

typedef struct older_device {
	WCHAR id[256], name[256];
	UINT32 role;
	WAVEFORMATEXTENSIBLE format;
} older_device;

/* The default device plays for consoles, multimedia, communications and games. */
#define EVERY_ROLE 0xf

static engine *from_older(void *iface) { return CONTAINING_RECORD(iface, engine, older); }
#define NEWER(iface) (&from_older(iface)->IXAudio2_iface)

static HRESULT WINAPI older_query(void *iface, REFIID iid, void **out) { return IXAudio2_QueryInterface(NEWER(iface), iid, out); }
static ULONG WINAPI older_add(void *iface) { return IXAudio2_AddRef(NEWER(iface)); }
static ULONG WINAPI older_release(void *iface) { return IXAudio2_Release(NEWER(iface)); }

static IMMDevice *default_device(void)
{
	IMMDeviceEnumerator *devices;
	IMMDevice *device = NULL;
	if (FAILED(CoCreateInstance(&CLSID_MMDeviceEnumerator, NULL, CLSCTX_INPROC_SERVER, &IID_IMMDeviceEnumerator, (void **)&devices)))
		return NULL;
	if (FAILED(IMMDeviceEnumerator_GetDefaultAudioEndpoint(devices, eRender, eMultimedia, &device)))
		device = NULL;
	IMMDeviceEnumerator_Release(devices);
	return device;
}

static HRESULT WINAPI older_device_count(void *iface, UINT32 *out)
{
	IMMDevice *const device = default_device();
	if (!out)
		return E_INVALIDARG;
	*out = device != NULL;
	if (device)
		IMMDevice_Release(device);
	return S_OK;
}

static void copy_text(WCHAR *to, const WCHAR *from, UINT32 size)
{
	UINT32 index = 0;
	for (; from && from[index] && index + 1 < size; ++index)
		to[index] = from[index];
	to[index] = 0;
}

static HRESULT WINAPI older_device_details(void *iface, UINT32 index, older_device *out)
{
	IMMDevice *device;
	IAudioClient *client;
	IPropertyStore *properties;
	PROPVARIANT name = {.vt = VT_EMPTY};
	WAVEFORMATEX *format;
	WCHAR *id;
	if (!out)
		return E_INVALIDARG;
	if (index || !(device = default_device()))
		return XAUDIO2_E_INVALID_CALL;
	memset(out, 0, sizeof *out);
	out->role = EVERY_ROLE;
	if (SUCCEEDED(IMMDevice_GetId(device, &id))) {
		copy_text(out->id, id, ARRAYSIZE(out->id));
		CoTaskMemFree(id);
	}
	if (SUCCEEDED(IMMDevice_OpenPropertyStore(device, STGM_READ, &properties))) {
		if (SUCCEEDED(IPropertyStore_GetValue(properties, &PKEY_Device_FriendlyName, &name)) && name.vt == VT_LPWSTR)
			copy_text(out->name, name.pwszVal, ARRAYSIZE(out->name));
		PropVariantClear(&name);
		IPropertyStore_Release(properties);
	}
	if (SUCCEEDED(IMMDevice_Activate(device, &IID_IAudioClient, CLSCTX_INPROC_SERVER, NULL, (void **)&client))) {
		if (SUCCEEDED(IAudioClient_GetMixFormat(client, &format))) {
			const UINT32 size = sizeof *format + format->cbSize;
			memcpy(&out->format, format, size < sizeof out->format ? size : sizeof out->format);
			CoTaskMemFree(format);
		}
		IAudioClient_Release(client);
	}
	IMMDevice_Release(device);
	return S_OK;
}

static HRESULT WINAPI older_initialize(void *iface, UINT32 flags, UINT32 processor) { return S_OK; }

static HRESULT WINAPI older_register(void *iface, IXAudio2EngineCallback *callback)
{
	return IXAudio2_RegisterForCallbacks(NEWER(iface), callback);
}

static void WINAPI older_unregister(void *iface, IXAudio2EngineCallback *callback)
{
	IXAudio2_UnregisterForCallbacks(NEWER(iface), callback);
}

static HRESULT WINAPI older_source(void *iface, IXAudio2SourceVoice **out, const WAVEFORMATEX *format, UINT32 flags, float max_ratio,
	IXAudio2VoiceCallback *callback, const void *given, const XAUDIO2_EFFECT_CHAIN *effects)
{
	XAUDIO2_VOICE_SENDS made = {0};
	const XAUDIO2_VOICE_SENDS *sends = given;
	HRESULT result = HAS_SEND_FLAGS(from_older(iface)->version) ? S_OK : newer_sends(given, &made, &sends);
	if (SUCCEEDED(result))
		result = IXAudio2_CreateSourceVoice(NEWER(iface), out, format, flags, max_ratio, callback, sends, effects);
	HeapFree(GetProcessHeap(), 0, made.pSends);
	return result;
}

static HRESULT WINAPI older_submix(void *iface, IXAudio2SubmixVoice **out, UINT32 channels, UINT32 rate, UINT32 flags, UINT32 stage,
	const void *given, const XAUDIO2_EFFECT_CHAIN *effects)
{
	XAUDIO2_VOICE_SENDS made = {0};
	const XAUDIO2_VOICE_SENDS *sends = given;
	HRESULT result = HAS_SEND_FLAGS(from_older(iface)->version) ? S_OK : newer_sends(given, &made, &sends);
	if (SUCCEEDED(result))
		result = IXAudio2_CreateSubmixVoice(NEWER(iface), out, channels, rate, flags, stage, sends, effects);
	HeapFree(GetProcessHeap(), 0, made.pSends);
	return result;
}

static HRESULT WINAPI older_mastering(void *iface, IXAudio2MasteringVoice **out, UINT32 channels, UINT32 rate, UINT32 flags, UINT32 device,
	const XAUDIO2_EFFECT_CHAIN *effects)
{
	if (device)
		return E_INVALIDARG;
	return IXAudio2_CreateMasteringVoice(NEWER(iface), out, channels, rate, flags, NULL, effects, AudioCategory_GameEffects);
}

static HRESULT WINAPI older_start(void *iface) { return IXAudio2_StartEngine(NEWER(iface)); }
static void WINAPI older_stop(void *iface) { IXAudio2_StopEngine(NEWER(iface)); }
static HRESULT WINAPI older_commit(void *iface, UINT32 operation_set) { return IXAudio2_CommitChanges(NEWER(iface), operation_set); }

static void WINAPI older_performance(void *iface, XAUDIO2_PERFORMANCE_DATA *out)
{
	IXAudio2_GetPerformanceData(NEWER(iface), out);
	/* Up to 2.2 the count of submix voices is where the count of resamplers came to be. */
	if (out && from_older(iface)->version <= 2)
		out->ActiveResamplerCount = out->ActiveSubmixVoiceCount;
}

static void WINAPI older_debug(void *iface, const XAUDIO2_DEBUG_CONFIGURATION *configuration, void *reserved) {}

static const void *const older_methods[] = {older_query, older_add, older_release, older_device_count, older_device_details,
	older_initialize, older_register, older_unregister, older_source, older_submix, older_mastering, older_start, older_stop, older_commit,
	older_performance, older_debug};
