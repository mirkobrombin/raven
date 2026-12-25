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
	*out = IsEqualGUID(iid, &IID_IUnknown) || is_xapo(iid) ? (void *)&self->IXAPO_iface :
		is_xapo_parameters(iid) ? (void *)&self->IXAPOParameters_iface : NULL;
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

static HRESULT WINAPI xapo_input(IXAPO *iface, const WAVEFORMATEX *output, const WAVEFORMATEX *input, WAVEFORMATEX **nearest)
{
	if (nearest)
		*nearest = NULL;
	return takes(from_xapo(iface), input, output) ? S_OK : XAPO_E_FORMAT_UNSUPPORTED;
}

static HRESULT WINAPI xapo_output(IXAPO *iface, const WAVEFORMATEX *input, const WAVEFORMATEX *output, WAVEFORMATEX **nearest)
{
	if (nearest)
		*nearest = NULL;
	return takes(from_xapo(iface), input, output) ? S_OK : XAPO_E_FORMAT_UNSUPPORTED;
}

static HRESULT WINAPI xapo_initialize(IXAPO *iface, const void *data, UINT32 size)
{
	builtin *self = from_xapo(iface);
	return self->class->initialize ? self->class->initialize(self, data, size) : S_OK;
}

static void WINAPI xapo_reset(IXAPO *iface)
{
	builtin *self = from_xapo(iface);
	EnterCriticalSection(&self->lock);
	if (self->state && self->class->reset)
		self->class->reset(self);
	LeaveCriticalSection(&self->lock);
}

static HRESULT WINAPI xapo_lock(IXAPO *iface, UINT32 inputs, const XAPO_LOCKFORPROCESS_BUFFER_PARAMETERS *in, UINT32 outputs,
	const XAPO_LOCKFORPROCESS_BUFFER_PARAMETERS *out)
{
	builtin *self = from_xapo(iface);
	if (inputs != 1 || outputs != 1 || !in || !out || !takes(self, in->pFormat, out->pFormat))
		return XAPO_E_FORMAT_UNSUPPORTED;
	EnterCriticalSection(&self->lock);
	self->in_channels = in->pFormat->nChannels;
	self->out_channels = out->pFormat->nChannels;
	self->rate = in->pFormat->nSamplesPerSec;
	self->max_frames = in->MaxFrameCount;
	HeapFree(GetProcessHeap(), 0, self->state);
	self->state = NULL;
	const HRESULT result = self->class->lock(self);
	LeaveCriticalSection(&self->lock);
	return result;
}

static void WINAPI xapo_unlock(IXAPO *iface)
{
	builtin *self = from_xapo(iface);
	EnterCriticalSection(&self->lock);
	HeapFree(GetProcessHeap(), 0, self->state);
	self->state = NULL;
	LeaveCriticalSection(&self->lock);
}

static void WINAPI xapo_process(IXAPO *iface, UINT32 inputs, const XAPO_PROCESS_BUFFER_PARAMETERS *in, UINT32 outputs,
	XAPO_PROCESS_BUFFER_PARAMETERS *out, BOOL enabled)
{
	builtin *self = from_xapo(iface);
	const UINT32 frames = in->ValidFrameCount, from = self->in_channels, to = self->out_channels;
	const float *source = in->pBuffer;
	float *target = out->pBuffer;
	EnterCriticalSection(&self->lock);
	if (enabled && self->state)
		self->class->process(self, source, target, frames, in->BufferFlags == XAPO_BUFFER_SILENT);
	else if (source != target || from != to)
		for (UINT32 index = 0; index < frames; ++index)
			for (UINT32 channel = 0; channel < to; ++channel)
				target[index * to + channel] = source[index * from + channel % from];
	LeaveCriticalSection(&self->lock);
	out->BufferFlags = enabled && self->class->tail ? XAPO_BUFFER_VALID : in->BufferFlags;
	out->ValidFrameCount = frames;
}

static UINT32 WINAPI xapo_frames(IXAPO *iface, UINT32 frames) { return frames; }

static HRESULT WINAPI parameters_query(IXAPOParameters *iface, REFIID iid, void **out)
{
	return xapo_query(&from_parameters(iface)->IXAPO_iface, iid, out);
}

static ULONG WINAPI parameters_add_ref(IXAPOParameters *iface) { return xapo_add_ref(&from_parameters(iface)->IXAPO_iface); }
static ULONG WINAPI parameters_release(IXAPOParameters *iface) { return xapo_release(&from_parameters(iface)->IXAPO_iface); }

/* Parameters of the class's size that it finds valid; others are ignored, as XAPOs take them without a result. */
static void WINAPI parameters_set(IXAPOParameters *iface, const void *parameters, UINT32 size)
{
	builtin *self = from_parameters(iface);
	BYTE converted[64];
	if (parameters && self->class->convert && self->class->convert(converted, (void *)parameters, size, FALSE)) {
		parameters = converted;
		size = self->class->parameters_size;
	}
	EnterCriticalSection(&self->lock);
	if (parameters && size == self->class->parameters_size && (!self->class->valid || self->class->valid(self, parameters))) {
		memcpy(self->parameters, parameters, size);
		if (self->state && self->class->changed)
			self->class->changed(self);
	}
	LeaveCriticalSection(&self->lock);
}

static void WINAPI parameters_get(IXAPOParameters *iface, void *parameters, UINT32 size)
{
	builtin *self = from_parameters(iface);
	EnterCriticalSection(&self->lock);
	if (self->class->read)
		self->class->read(self, parameters, size);
	else if (parameters && self->class->convert && self->class->convert(self->parameters, parameters, size, TRUE))
		;
	else if (parameters && size == self->class->parameters_size)
		memcpy(parameters, self->parameters, size);
	LeaveCriticalSection(&self->lock);
}

static const IXAPOVtbl xapo_vtbl = {xapo_query, xapo_add_ref, xapo_release, xapo_registration, xapo_input, xapo_output, xapo_initialize,
	xapo_reset, xapo_lock, xapo_unlock, xapo_process, xapo_frames, xapo_frames};
static const IXAPOParametersVtbl parameters_vtbl = {parameters_query, parameters_add_ref, parameters_release, parameters_set,
	parameters_get};

HRESULT builtin_create(const builtin_class *class, const void *defaults, IUnknown **out)
{
	if (!out)
		return E_POINTER;
	builtin *self = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof *self + class->parameters_size);
	if (!(*out = (IUnknown *)self))
		return E_OUTOFMEMORY;
	self->IXAPO_iface.lpVtbl = (IXAPOVtbl *)&xapo_vtbl;
	self->IXAPOParameters_iface.lpVtbl = (IXAPOParametersVtbl *)&parameters_vtbl;
	self->refs = 1;
	self->class = class;
	self->parameters = self + 1;
	if (defaults)
		memcpy(self->parameters, defaults, class->parameters_size);
	InitializeCriticalSection(&self->lock);
	return S_OK;
}
