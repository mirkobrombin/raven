/* SPDX-License-Identifier: MIT
 *
 * The engine: XAudio2Create, IXAudio2 and IXAudio2Extension. The engine is started when it is made; the voices it makes are its own, and
 * its last release destroys those left. Operation sets are applied when they are given, so CommitChanges has nothing left to apply.
 */
#define INITGUID
#include "xaudio2_private.h"

static HRESULT WINAPI engine_query(IXAudio2 *iface, REFIID iid, void **out)
{
	engine *self = engine_from(iface);
	if (!out)
		return E_POINTER;
	if (IsEqualGUID(iid, &IID_IUnknown) || IsEqualGUID(iid, &IID_IXAudio2))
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

/* A voice of any kind but mastering needs the mastering voice to exist; effects are not available here. */
static HRESULT check_voice(engine *self, const XAUDIO2_EFFECT_CHAIN *effects)
{
	if (!self->mastering)
		return XAUDIO2_E_INVALID_CALL;
	if (effects && effects->EffectCount) {
		OutputDebugStringA("raven-xaudio2: effect chains are not available\n");
		return E_NOTIMPL;
	}
	return S_OK;
}
