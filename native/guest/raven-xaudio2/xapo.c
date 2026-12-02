/* SPDX-License-Identifier: MIT
 *
 * The XAPOs xaudio2_9.dll makes itself: one object for each, whose class gives its registration flags, the channels it takes and gives,
 * its state for the formats it is locked for and its pass over 32-bit float frames. A disabled effect passes its frames on, channel by
 * channel and repeating them when it gives more than it takes. Its parameters are copied in and out under its own lock, which its pass
 * holds too, so a program may set them from any thread.
 */
#include "xaudio2_private.h"

#define XAPO_E_FORMAT_UNSUPPORTED ((HRESULT)0x88970001)

static const GUID subtype_float = {0x00000003, 0x0000, 0x0010, {0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71}};

static builtin *from_xapo(IXAPO *iface) { return CONTAINING_RECORD(iface, builtin, IXAPO_iface); }
static builtin *from_parameters(IXAPOParameters *iface) { return CONTAINING_RECORD(iface, builtin, IXAPOParameters_iface); }

static HRESULT WINAPI xapo_query(IXAPO *iface, REFIID iid, void **out)
{
	builtin *self = from_xapo(iface);
	*out = IsEqualGUID(iid, &IID_IUnknown) || IsEqualGUID(iid, &IID_IXAPO) ? (void *)&self->IXAPO_iface :
		IsEqualGUID(iid, &IID_IXAPOParameters) ? (void *)&self->IXAPOParameters_iface : NULL;
	if (!*out)
		return E_NOINTERFACE;
	InterlockedIncrement(&self->refs);
	return S_OK;
}

static ULONG WINAPI xapo_add_ref(IXAPO *iface) { return InterlockedIncrement(&from_xapo(iface)->refs); }

static ULONG WINAPI xapo_release(IXAPO *iface)
{
	builtin *self = from_xapo(iface);
	const ULONG refs = InterlockedDecrement(&self->refs);
	if (!refs) {
		HeapFree(GetProcessHeap(), 0, self->state);
		DeleteCriticalSection(&self->lock);
		HeapFree(GetProcessHeap(), 0, self);
	}
	return refs;
}

static HRESULT WINAPI xapo_registration(IXAPO *iface, XAPO_REGISTRATION_PROPERTIES **out)
{
	builtin *self = from_xapo(iface);
	if (!(*out = CoTaskMemAlloc(sizeof **out)))
		return E_OUTOFMEMORY;
	memset(*out, 0, sizeof **out);
	(*out)->clsid = *self->class->clsid;
	(*out)->Flags = self->class->flags;
	(*out)->MinInputBufferCount = (*out)->MaxInputBufferCount = (*out)->MinOutputBufferCount = (*out)->MaxOutputBufferCount = 1;
	return S_OK;
}

static BOOL takes(const builtin *self, const WAVEFORMATEX *in, const WAVEFORMATEX *out)
{
	const BOOL is_float = in->wFormatTag == WAVE_FORMAT_IEEE_FLOAT || (in->wFormatTag == WAVE_FORMAT_EXTENSIBLE &&
		IsEqualGUID(&((const WAVEFORMATEXTENSIBLE *)in)->SubFormat, &subtype_float));
	return is_float && in->wBitsPerSample == 32 && out->wBitsPerSample == 32 && in->nSamplesPerSec == out->nSamplesPerSec &&
		self->class->formats(in->nChannels, out->nChannels, in->nSamplesPerSec);
}

