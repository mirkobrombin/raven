/* SPDX-License-Identifier: MIT
 *
 * The engine: XAudio2Create, IXAudio2 and IXAudio2Extension. The engine is started when it is made; the voices it makes are its own, and
 * its last release destroys those left. Operation sets are applied when they are given, so CommitChanges has nothing left to apply.
 */
#define INITGUID
#include "xaudio2_private.h"

/* IXAudio2 up to 2.7, and that of 2.8, whose methods are those of 2.9. */
static const GUID older_xaudio2 = {0x8bcf1f58, 0x9fe7, 0x4583, {0x8a, 0xc6, 0xe2, 0xad, 0xc4, 0x65, 0xc8, 0xbb}};
static const GUID xaudio2_eight = {0x60d8dac8, 0x5aa1, 0x4e8e, {0xb5, 0x97, 0x2f, 0x5e, 0x28, 0x83, 0xd4, 0x84}};

static HRESULT WINAPI engine_query(IXAudio2 *iface, REFIID iid, void **out)
{
	engine *self = engine_from(iface);
	if (!out)
		return E_POINTER;
	if (self->older && (IsEqualGUID(iid, &IID_IUnknown) || IsEqualGUID(iid, &older_xaudio2)))
		*out = &self->older;
	else if (!self->older && (IsEqualGUID(iid, &IID_IUnknown) || IsEqualGUID(iid, &IID_IXAudio2) || IsEqualGUID(iid, &xaudio2_eight)))
		*out = &self->IXAudio2_iface;
	else if (IsEqualGUID(iid, &IID_IXAudio2Extension))
		*out = &self->IXAudio2Extension_iface;
	else {
		*out = NULL;
		return E_NOINTERFACE;
	}
	InterlockedIncrement(&self->refs);
	return S_OK;
}

static ULONG WINAPI engine_add(IXAudio2 *iface) { return InterlockedIncrement(&engine_from(iface)->refs); }

static ULONG WINAPI engine_release(IXAudio2 *iface)
{
	engine *self = engine_from(iface);
	const LONG refs = InterlockedDecrement(&self->refs);
	if (refs)
		return refs;
	stream_close(self);
	while (self->voices)
		voice_free(self->voices);
	HeapFree(GetProcessHeap(), 0, self->scratch);
	DeleteCriticalSection(&self->lock);
	HeapFree(GetProcessHeap(), 0, self);
	return 0;
}

static HRESULT WINAPI engine_register(IXAudio2 *iface, IXAudio2EngineCallback *callback)
{
	engine *self = engine_from(iface);
	HRESULT result = S_OK;
	if (!callback)
		return E_INVALIDARG;
	EnterCriticalSection(&self->lock);
	UINT32 index = 0;
	while (index < self->callback_count && self->callbacks[index] != callback)
		++index;
	if (index == self->callback_count) {
		if (index < ARRAYSIZE(self->callbacks))
			self->callbacks[self->callback_count++] = callback;
		else
			result = E_OUTOFMEMORY;
	}
	LeaveCriticalSection(&self->lock);
	return result;
}

static void WINAPI engine_unregister(IXAudio2 *iface, IXAudio2EngineCallback *callback)
{
	engine *self = engine_from(iface);
	EnterCriticalSection(&self->lock);
	for (UINT32 index = 0; index < self->callback_count; ++index)
		if (self->callbacks[index] == callback) {
			memmove(self->callbacks + index, self->callbacks + index + 1, (self->callback_count - index - 1) * sizeof *self->callbacks);
			--self->callback_count;
			break;
		}
	LeaveCriticalSection(&self->lock);
}

/* A voice of any kind but mastering needs the mastering voice to exist. */
static HRESULT check_voice(engine *self)
{
	return self->mastering ? S_OK : XAUDIO2_E_INVALID_CALL;
}

static HRESULT WINAPI engine_source(IXAudio2 *iface, IXAudio2SourceVoice **out, const WAVEFORMATEX *format, UINT32 flags, float max_ratio,
	IXAudio2VoiceCallback *callback, const XAUDIO2_VOICE_SENDS *sends, const XAUDIO2_EFFECT_CHAIN *effects)
{
	engine *self = engine_from(iface);
	voice *made = NULL;
	if (!out || !format)
		return E_INVALIDARG;
	*out = NULL;
	if (max_ratio < XAUDIO2_MIN_FREQ_RATIO || max_ratio > XAUDIO2_MAX_FREQ_RATIO)
		return E_INVALIDARG;
	EnterCriticalSection(&self->lock);
	DWORD mask = 0;
	HRESULT result = check_voice(self);
	if (SUCCEEDED(result) && SUCCEEDED(result = source_format(format, &mask)))
		result = voice_create(self, SOURCE_VOICE, format->nChannels, format->nSamplesPerSec, mask, flags, 0, sends, effects,
			&made);
	if (SUCCEEDED(result)) {
		source_take_format(made, format);
		made->callback = callback;
		made->max_ratio = max_ratio;
		made->ratio = 1;
		made->position = 1;
		*out = &made->iface.source;
	}
	LeaveCriticalSection(&self->lock);
	return result;
}

static HRESULT WINAPI engine_submix(IXAudio2 *iface, IXAudio2SubmixVoice **out, UINT32 channels, UINT32 rate, UINT32 flags, UINT32 stage,
	const XAUDIO2_VOICE_SENDS *sends, const XAUDIO2_EFFECT_CHAIN *effects)
{
	engine *self = engine_from(iface);
	voice *made = NULL;
	if (!out || !channels || channels > XAUDIO2_MAX_AUDIO_CHANNELS || rate < XAUDIO2_MIN_SAMPLE_RATE || rate > XAUDIO2_MAX_SAMPLE_RATE)
		return E_INVALIDARG;
	*out = NULL;
	EnterCriticalSection(&self->lock);
	HRESULT result = check_voice(self);
	if (SUCCEEDED(result) && SUCCEEDED(result = voice_create(self, SUBMIX_VOICE, channels, rate, 0, flags, stage, sends, effects, &made)))
		*out = &made->iface.submix;
	LeaveCriticalSection(&self->lock);
	return result;
}

/* The one mastering voice, of two channels and 48 kHz unless asked otherwise, as the engine's stream is; the device is the default one. */
static HRESULT WINAPI engine_mastering(IXAudio2 *iface, IXAudio2MasteringVoice **out, UINT32 channels, UINT32 rate, UINT32 flags,
	const WCHAR *device, const XAUDIO2_EFFECT_CHAIN *effects, AUDIO_STREAM_CATEGORY category)
{
	engine *self = engine_from(iface);
	voice *made = NULL;
	if (!out)
		return E_INVALIDARG;
	*out = NULL;
	channels = channels == XAUDIO2_DEFAULT_CHANNELS ? 2 : channels;
	rate = rate == XAUDIO2_DEFAULT_SAMPLERATE ? 48000 : rate;
	if (channels > XAUDIO2_MAX_AUDIO_CHANNELS || rate < XAUDIO2_MIN_SAMPLE_RATE || rate > XAUDIO2_MAX_SAMPLE_RATE ||
		rate % XAUDIO2_QUANTUM_DENOMINATOR)
		return E_INVALIDARG;
	EnterCriticalSection(&self->lock);
	HRESULT result = self->mastering ? XAUDIO2_E_INVALID_CALL : S_OK;
	if (SUCCEEDED(result))
		result = voice_create(self, MASTERING_VOICE, channels, rate, 0, flags, 0, NULL, effects, &made);
	if (SUCCEEDED(result)) {
		self->mastering = made;
		if (FAILED(result = stream_open(self))) {
			self->mastering = NULL;
			voice_free(made);
		} else
			*out = &made->iface.mastering;
	}
	LeaveCriticalSection(&self->lock);
	return result;
}

static HRESULT WINAPI engine_start(IXAudio2 *iface)
{
	engine *self = engine_from(iface);
	EnterCriticalSection(&self->lock);
	self->started = TRUE;
	LeaveCriticalSection(&self->lock);
	return S_OK;
}

static void WINAPI engine_stop(IXAudio2 *iface)
{
	engine *self = engine_from(iface);
	EnterCriticalSection(&self->lock);
	self->started = FALSE;
	LeaveCriticalSection(&self->lock);
}

static HRESULT WINAPI engine_commit(IXAudio2 *iface, UINT32 operation_set) { return S_OK; }

static void WINAPI engine_performance(IXAudio2 *iface, XAUDIO2_PERFORMANCE_DATA *out)
{
	engine *self = engine_from(iface);
	if (!out)
		return;
	EnterCriticalSection(&self->lock);
	*out = self->performance;
	out->TotalSourceVoiceCount = out->ActiveSourceVoiceCount = out->ActiveSubmixVoiceCount = 0;
	for (voice *each = self->voices; each; each = each->next)
		if (each->kind == SOURCE_VOICE) {
			++out->TotalSourceVoiceCount;
			out->ActiveSourceVoiceCount += each->started;
		} else if (each->kind == SUBMIX_VOICE)
			++out->ActiveSubmixVoiceCount;
	LeaveCriticalSection(&self->lock);
}

static void WINAPI engine_debug(IXAudio2 *iface, const XAUDIO2_DEBUG_CONFIGURATION *configuration, void *reserved) {}

static const IXAudio2Vtbl engine_vtbl = {engine_query, engine_add, engine_release, engine_register, engine_unregister, engine_source,
	engine_submix, engine_mastering, engine_start, engine_stop, engine_commit, engine_performance, engine_debug};

/* IXAudio2Extension: the quantum of a processing pass, and the processor the engine runs on. */
static engine *extension_engine(IXAudio2Extension *iface) { return CONTAINING_RECORD(iface, engine, IXAudio2Extension_iface); }

static HRESULT WINAPI extension_query(IXAudio2Extension *iface, REFIID iid, void **out)
{
	return engine_query(&extension_engine(iface)->IXAudio2_iface, iid, out);
}

static ULONG WINAPI extension_add(IXAudio2Extension *iface) { return engine_add(&extension_engine(iface)->IXAudio2_iface); }
static ULONG WINAPI extension_release(IXAudio2Extension *iface) { return engine_release(&extension_engine(iface)->IXAudio2_iface); }

static void WINAPI extension_quantum(IXAudio2Extension *iface, UINT32 *numerator, UINT32 *denominator)
{
	if (numerator)
		*numerator = XAUDIO2_QUANTUM_NUMERATOR;
	if (denominator)
		*denominator = XAUDIO2_QUANTUM_DENOMINATOR;
}

static void WINAPI extension_processor(IXAudio2Extension *iface, XAUDIO2_PROCESSOR *out)
{
	if (out)
		*out = XAUDIO2_DEFAULT_PROCESSOR;
}

static const IXAudio2ExtensionVtbl extension_vtbl = {extension_query, extension_add, extension_release, extension_quantum,
	extension_processor};

HRESULT WINAPI XAudio2CreateWithVersionInfo(IXAudio2 **out, UINT32 flags, XAUDIO2_PROCESSOR processor, DWORD version)
{
	if (!out)
		return E_INVALIDARG;
	*out = NULL;
	engine *self = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof *self);
	if (!self)
		return E_OUTOFMEMORY;
	self->IXAudio2_iface.lpVtbl = (IXAudio2Vtbl *)&engine_vtbl;
	self->IXAudio2Extension_iface.lpVtbl = (IXAudio2ExtensionVtbl *)&extension_vtbl;
	self->refs = 1;
	self->version = 9;
	self->started = TRUE;
	InitializeCriticalSection(&self->lock);
	*out = &self->IXAudio2_iface;
	return S_OK;
}

HRESULT WINAPI XAudio2Create(IXAudio2 **out, UINT32 flags, XAUDIO2_PROCESSOR processor)
{
	return XAudio2CreateWithVersionInfo(out, flags, processor, 0);
}

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, void *reserved)
{
	if (reason == DLL_PROCESS_ATTACH)
		DisableThreadLibraryCalls(instance);
	return TRUE;
}
