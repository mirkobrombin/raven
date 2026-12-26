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
	WCHAR id[OUTPUT_TEXT], name[OUTPUT_TEXT];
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

BOOL default_output(WCHAR *id, WCHAR *name, WAVEFORMATEXTENSIBLE *format)
{
	IMMDevice *const device = default_device();
	IAudioClient *client;
	IPropertyStore *properties;
	PROPVARIANT value = {.vt = VT_EMPTY};
	WAVEFORMATEX *mixed;
	WCHAR *text;
	if (!device)
		return FALSE;
	if (id) {
		*id = 0;
		if (SUCCEEDED(IMMDevice_GetId(device, &text))) {
			copy_text(id, text, OUTPUT_TEXT);
			CoTaskMemFree(text);
		}
	}
	if (name) {
		*name = 0;
		if (SUCCEEDED(IMMDevice_OpenPropertyStore(device, STGM_READ, &properties))) {
			if (SUCCEEDED(IPropertyStore_GetValue(properties, &PKEY_Device_FriendlyName, &value)) && value.vt == VT_LPWSTR)
				copy_text(name, value.pwszVal, OUTPUT_TEXT);
			PropVariantClear(&value);
			IPropertyStore_Release(properties);
		}
	}
	if (format && SUCCEEDED(IMMDevice_Activate(device, &IID_IAudioClient, CLSCTX_INPROC_SERVER, NULL, (void **)&client))) {
		if (SUCCEEDED(IAudioClient_GetMixFormat(client, &mixed))) {
			const UINT32 size = sizeof *mixed + mixed->cbSize;
			memcpy(format, mixed, size < sizeof *format ? size : sizeof *format);
			CoTaskMemFree(mixed);
		}
		IAudioClient_Release(client);
	}
	IMMDevice_Release(device);
	return TRUE;
}

static HRESULT WINAPI older_device_details(void *iface, UINT32 index, older_device *out)
{
	older_device made = {.role = EVERY_ROLE};
	if (!out)
		return E_INVALIDARG;
	if (index || !default_output(made.id, made.name, &made.format))
		return XAUDIO2_E_INVALID_CALL;
	*out = made;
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

engine *engine_given(void *iface)
{
	const void *const methods = *(const void *const *)iface;
	return methods == older_methods ? from_older(iface) : methods == &engine_vtbl ? engine_from(iface) : NULL;
}

/* ---- classes ---- */

enum made { AN_ENGINE, A_REVERB, A_METER };

typedef struct older_class {
	const IClassFactoryVtbl *lpVtbl;
	GUID clsid;
	enum made makes;
	UINT32 version;
} older_class;

static HRESULT make_engine(UINT32 version, IUnknown **out)
{
	IXAudio2 *made;
	engine *self;
	const HRESULT result = XAudio2CreateWithVersionInfo(&made, 0, XAUDIO2_DEFAULT_PROCESSOR, 0);
	if (FAILED(result))
		return result;
	make_voice_tables();
	self = engine_from(made);
	self->older = older_methods;
	self->version = version;
	*out = (IUnknown *)&self->older;
	return S_OK;
}

static HRESULT WINAPI class_query(IClassFactory *iface, REFIID iid, void **out)
{
	*out = IsEqualGUID(iid, &IID_IUnknown) || IsEqualGUID(iid, &IID_IClassFactory) ? iface : NULL;
	return *out ? S_OK : E_NOINTERFACE;
}

static ULONG WINAPI class_add(IClassFactory *iface) { return 2; }
static ULONG WINAPI class_release(IClassFactory *iface) { return 1; }

static HRESULT WINAPI class_create(IClassFactory *iface, IUnknown *outer, REFIID iid, void **out)
{
	const older_class *const self = (const older_class *)iface;
	IUnknown *made;
	HRESULT result;
	*out = NULL;
	if (outer)
		return CLASS_E_NOAGGREGATION;
	result = self->makes == AN_ENGINE ? make_engine(self->version, &made) : self->makes == A_REVERB ? CreateAudioReverb(&made) : CreateAudioVolumeMeter(&made);
	if (FAILED(result))
		return result;
	result = IUnknown_QueryInterface(made, iid, out);
	IUnknown_Release(made);
	return result;
}

static HRESULT WINAPI class_lock(IClassFactory *iface, BOOL lock) { return S_OK; }

static const IClassFactoryVtbl class_vtbl = {class_query, class_add, class_release, class_create, class_lock};

/* Each version has classes of its own: the engine, the engine that checks its caller, the volume meter and the reverb. */
static const older_class classes[] = {
#define VERSION(number, plain, checking, meter, reverb) {&class_vtbl, plain, AN_ENGINE, number}, {&class_vtbl, checking, AN_ENGINE, number}, \
	{&class_vtbl, meter, A_METER, number}, {&class_vtbl, reverb, A_REVERB, number}
#define G(a, b, c, d, e, f, g, h, i, j, k) {0x##a, 0x##b, 0x##c, {0x##d, 0x##e, 0x##f, 0x##g, 0x##h, 0x##i, 0x##j, 0x##k}}
	VERSION(0, G(fac23f48, 31f5, 45a8, b4, 9b, 52, 25, d6, 14, 01, aa), G(fac23f48, 31f5, 45a8, b4, 9b, 52, 25, d6, 14, 01, db),
		G(c0c56f46, 29b1, 44e9, 99, 39, a3, 2c, e8, 68, 67, e2), G(6f6ea3a9, 2cf5, 41cf, 91, c1, 21, 70, b1, 54, 00, 63)),
	VERSION(1, G(e21a7345, eb21, 468e, be, 50, 80, 4d, b9, 7c, f7, 08), G(f7a76c21, 53d4, 46bb, ac, 53, 8b, 45, 9c, ae, 46, bd),
		G(c1e3f122, a2ea, 442c, 85, 4f, 20, d9, 8f, 83, 57, a1), G(f4769300, b949, 4df9, b3, 33, 00, d3, 39, 32, e9, a6)),
	VERSION(2, G(b802058a, 464a, 42db, bc, 10, b6, 50, d6, f2, 58, 6a), G(97dfb7e7, 5161, 4015, 87, a9, c7, 9e, 6a, 19, 52, cc),
		G(f5ca7b34, 8055, 42c0, b8, 36, 21, 61, 29, eb, 7e, 30), G(629cf0de, 3ecc, 41e7, 99, 26, f7, e4, 3e, eb, ec, 51)),
	VERSION(3, G(4c5e637a, 16c7, 4de3, 9c, 46, 5e, d2, 21, 81, 96, 2d), G(ef0aa05d, 8075, 4e5d, be, ad, 45, be, 0c, 3c, cb, b3),
		G(e180344b, ac83, 4483, 95, 9e, 18, a5, c5, 6a, 5e, 19), G(9cab402c, 1d37, 44b4, 88, 6d, fa, 4f, 36, 17, 0a, 4c)),
	VERSION(4, G(03219e78, 5bc3, 44d1, b9, 2e, f6, 3d, 89, cc, 65, 26), G(4256535c, 1ea4, 4d4b, 8a, d5, f9, db, 76, 2e, ca, 9e),
		G(c7338b95, 52b8, 4542, aa, 79, 42, eb, 01, 6c, 8c, 1c), G(8bb7778b, 645b, 4475, 9a, 73, 1d, e3, 17, 0b, d3, af)),
	VERSION(5, G(4c9b6dde, 6809, 46e6, a2, 78, 9b, 6a, 97, 58, 86, 70), G(715bdd1a, aa82, 436b, b0, fa, 6a, ce, a3, 9b, d0, a1),
		G(2139e6da, c341, 4774, 9a, c3, b4, e0, 26, 34, 7f, 64), G(d06df0d0, 8518, 441e, 82, 2f, 54, 51, d5, c5, 95, b8)),
	VERSION(6, G(3eda9b49, 2085, 498b, 9b, b2, 39, a6, 77, 84, 93, de), G(47199894, 7cc2, 444d, 98, 73, ce, d2, 56, 2c, c6, 0e),
		G(e48c5a3f, 93ef, 43bb, a0, 92, 2c, 7c, eb, 94, 6f, 27), G(cecec95a, d894, 491a, be, e3, 5e, 10, 6f, b5, 9f, 2d)),
	VERSION(7, G(5a508685, a254, 4fba, 9b, 82, 9a, 24, b0, 03, 06, af), G(db05ea35, 0329, 4d4b, a5, 3a, 6d, ea, d0, 3d, 38, 52),
		G(cac1105f, 619b, 4d04, 83, 1a, 44, e1, cb, f1, 2d, 57), G(6a93130e, 1d53, 41d1, a9, cf, e7, 58, 80, 0b, b1, 79)),
};

HRESULT WINAPI raven_older_class_object(REFCLSID clsid, REFIID iid, void **out)
{
	if (!out)
		return E_INVALIDARG;
	*out = NULL;
	for (UINT32 index = 0; index < ARRAYSIZE(classes); ++index)
		if (IsEqualGUID(clsid, &classes[index].clsid))
			return class_query((IClassFactory *)&classes[index], iid, out);
	return CLASS_E_CLASSNOTAVAILABLE;
}

/* ---- what their own libraries give by name ---- */

HRESULT __cdecl raven_older_fx(REFCLSID clsid, IUnknown **out) { return CreateFX(clsid, out, NULL, 0); }

/* X3DAudio up to 1.2 took its arguments off the stack itself. */
HRESULT __cdecl X3DAudioInitialize(UINT32 mask, float speed, BYTE *handle);
void __cdecl X3DAudioCalculate(const BYTE *handle, const void *listener, const void *emitter, UINT32 flags, void *settings);

void WINAPI raven_older_x3daudio_initialize(UINT32 mask, float speed, BYTE *handle) { X3DAudioInitialize(mask, speed, handle); }

void WINAPI raven_older_x3daudio_calculate(const BYTE *handle, const void *listener, const void *emitter, UINT32 flags, void *settings)
{
	X3DAudioCalculate(handle, listener, emitter, flags, settings);
}

HRESULT WINAPI raven_can_unload(void) { return S_FALSE; }
HRESULT WINAPI raven_registered(void) { return S_OK; }
