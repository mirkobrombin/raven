/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven audio endpoint component: mmdevapi.dll, the device enumerator programs find the speakers through and the audio clients
 * (WASAPI) they play sound with.
 *
 * There is one output device and one input device, each the default one of its flow. A stream plays through the runtime's wave
 * output, or records through its wave input, which take any PCM or floating point format, so every such format is supported in shared
 * mode and none is converted here. A stream hands each buffer the program releases to the wave output at once, paused until the program starts the
 * stream; the padding is what was released and not played yet, and the clock stands where the wave output says the speaker is. The
 * volumes of the session, the stream and the endpoint scale the samples as they are handed over.
 * Exclusive mode is refused, as on a device whose owner does not allow it, and notifications are accepted but never raised.
 * ActivateAudioInterfaceAsync activates an endpoint's interfaces for Windows Runtime programs, by the device interface path
 * Windows.Media.Devices.MediaDevice gives, and calls the program's handler from a thread of the multithreaded apartment. */
#define INITGUID
#define CINTERFACE
#define COBJMACROS
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <mmsystem.h>
#include <mmreg.h>
#include <ks.h>
#include <ksmedia.h>
#include <propsys.h>
#include <mmdeviceapi.h>
#include <audioclient.h>
#include <audiopolicy.h>
#include <endpointvolume.h>
#include <functiondiscoverykeys_devpkey.h>
#include <stddef.h>
#include "endpoint_path.h"

#define ALLOC(size) HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, (size))
#define FREE(block) HeapFree(GetProcessHeap(), 0, (block))
#define OWNER(type, member, iface) ((type *)((char *)(iface) - offsetof(type, member)))

/* The results of the audio client (AUDCLNT_E_*), which mingw spells through macros of its own. */
#define E_NOT_INITIALIZED ((HRESULT)0x88890001L)
#define E_ALREADY_INITIALIZED ((HRESULT)0x88890002L)
#define E_WRONG_ENDPOINT_TYPE ((HRESULT)0x88890003L)
#define E_BUFFER_TOO_LARGE ((HRESULT)0x88890006L)
#define E_OUT_OF_ORDER ((HRESULT)0x88890007L)
#define E_UNSUPPORTED_FORMAT ((HRESULT)0x88890008L)
#define E_INVALID_SIZE ((HRESULT)0x88890009L)
#define E_NOT_STOPPED ((HRESULT)0x88890005L)
#define E_BUFFER_PENDING ((HRESULT)0x8889000BL)
#define E_DEVICE_IN_USE ((HRESULT)0x8889000AL)
#define E_BUFDURATION_PERIOD_NOT_EQUAL ((HRESULT)0x88890013L)
#define E_BUFFER_SIZE_ERROR ((HRESULT)0x88890016L)
#define E_EVENTHANDLE_NOT_EXPECTED ((HRESULT)0x88890011L)
#define E_EVENTHANDLE_NOT_SET ((HRESULT)0x88890014L)
#define E_INVALID_DEVICE_PERIOD ((HRESULT)0x88890020L)
#define E_NOT_FOUND ((HRESULT)0x80070490L)
#define E_ILLEGAL_METHOD_CALL ((HRESULT)0x8000000EL)
#define S_BUFFER_EMPTY ((HRESULT)0x08890001L)
#define STREAM_EVENTS 0x00040000
#define STREAM_LOOPBACK 0x00020000

/* The device mixes at 48 kHz, two channels of floating point samples, every 10 ms. */
#define MIX_RATE 48000
#define MIX_CHANNELS 2
#define PERIOD 100000
#define MIN_PERIOD 30000
/* The wave output keeps about a twentieth of a second ahead of the speaker. */
#define AHEAD_DIVISOR 20

DEFINE_GUID(CLSID_RavenMMDeviceEnumerator, 0xbcde0395, 0xe52f, 0x467c, 0x8e, 0x3d, 0xc4, 0x57, 0x92, 0x91, 0x69, 0x2e);
DEFINE_GUID(SUBTYPE_PCM, 0x00000001, 0x0000, 0x0010, 0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71);
DEFINE_GUID(SUBTYPE_FLOAT, 0x00000003, 0x0000, 0x0010, 0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71);

static const WCHAR render_id[] = L"{0.0.0.00000000}.{52415645-4e00-4155-4449-4f0000000001}";
static const WCHAR capture_id[] = L"{0.0.1.00000000}.{52415645-4e00-4155-4449-4f0000000002}";

static LONG objects;

static BOOL same(REFIID left, REFIID right)
{
	const DWORD *a = (const DWORD *)left, *b = (const DWORD *)right;
	return a[0] == b[0] && a[1] == b[1] && a[2] == b[2] && a[3] == b[3];
}

static UINT32 text_length(const WCHAR *text)
{
	UINT32 length = 0;
	while (text[length])
		++length;
	return length;
}

static WCHAR *task_text(const WCHAR *text)
{
	const UINT32 size = (text_length(text) + 1) * sizeof(WCHAR);
	WCHAR *copy = CoTaskMemAlloc(size);
	if (copy)
		memcpy(copy, text, size);
	return copy;
}

static HRESULT text_out(const WCHAR *text, WCHAR **out)
{
	if (!out)
		return E_POINTER;
	*out = task_text(text);
	return *out ? S_OK : E_OUTOFMEMORY;
}

/* The format the device mixes in, as the engine reports it. */
static void mix_format(WAVEFORMATEXTENSIBLE *format)
{
	memset(format, 0, sizeof(*format));
	format->Format.wFormatTag = WAVE_FORMAT_EXTENSIBLE;
	format->Format.nChannels = MIX_CHANNELS;
	format->Format.nSamplesPerSec = MIX_RATE;
	format->Format.wBitsPerSample = 32;
	format->Format.nBlockAlign = MIX_CHANNELS * 4;
	format->Format.nAvgBytesPerSec = MIX_RATE * MIX_CHANNELS * 4;
	format->Format.cbSize = sizeof(WAVEFORMATEXTENSIBLE) - sizeof(WAVEFORMATEX);
	format->Samples.wValidBitsPerSample = 32;
	format->dwChannelMask = SPEAKER_FRONT_LEFT | SPEAKER_FRONT_RIGHT;
	format->SubFormat = SUBTYPE_FLOAT;
}

/* The kinds of samples a stream carries. */
enum { SAMPLE_U8, SAMPLE_S16, SAMPLE_S24, SAMPLE_S32, SAMPLE_FLOAT };

/* The kind of samples of a PCM or floating point format the wave output plays, or -1 for any other format. */
static int sample_kind(const WAVEFORMATEX *format)
{
	if (!format)
		return -1;
	WORD tag = format->wFormatTag;
	if (tag == WAVE_FORMAT_EXTENSIBLE) {
		if (format->cbSize < sizeof(WAVEFORMATEXTENSIBLE) - sizeof(WAVEFORMATEX))
			return -1;
		const WAVEFORMATEXTENSIBLE *extended = (const WAVEFORMATEXTENSIBLE *)format;
		if (same(&extended->SubFormat, &SUBTYPE_PCM))
			tag = WAVE_FORMAT_PCM;
		else if (same(&extended->SubFormat, &SUBTYPE_FLOAT))
			tag = WAVE_FORMAT_IEEE_FLOAT;
		else
			return -1;
	}
	const WORD bits = format->wBitsPerSample;
	if (!format->nChannels || format->nChannels > 8 || format->nSamplesPerSec < 1000 || format->nSamplesPerSec > 384000 ||
		format->nBlockAlign != format->nChannels * (bits / 8))
		return -1;
	if (tag == WAVE_FORMAT_IEEE_FLOAT)
		return bits == 32 ? SAMPLE_FLOAT : -1;
	if (tag != WAVE_FORMAT_PCM)
		return -1;
	return bits == 8 ? SAMPLE_U8 : bits == 16 ? SAMPLE_S16 : bits == 24 ? SAMPLE_S24 : bits == 32 ? SAMPLE_S32 : -1;
}

static UINT32 format_size(const WAVEFORMATEX *format)
{
	/* What the tag has, not what cbSize claims, which a program may leave wild. */
	return format->wFormatTag == WAVE_FORMAT_EXTENSIBLE ? sizeof(WAVEFORMATEXTENSIBLE) : sizeof(WAVEFORMATEX);
}

/* ---- The volumes: the session's and the endpoint's are shared by every stream of the process. ---- */

static float session_level = 1.0f, endpoint_level = 1.0f;
static BOOL session_muted, endpoint_muted;

/* ---- The devices: the speakers and the microphone, each with its property store. ---- */

struct device {
	IMMDevice device;
	IMMEndpoint endpoint;
	IPropertyStore store;
	EDataFlow flow;
	const WCHAR *id, *name, *description;
	EndpointFormFactor form;
};

static const PROPERTYKEY *const device_keys[] = {&PKEY_Device_FriendlyName, &PKEY_Device_DeviceDesc, &PKEY_DeviceInterface_FriendlyName,
	&PKEY_AudioEndpoint_FormFactor, &PKEY_AudioEndpoint_PhysicalSpeakers, &PKEY_AudioEndpoint_GUID, &PKEY_AudioEngine_DeviceFormat};

static BOOL same_key(const PROPERTYKEY *left, const PROPERTYKEY *right)
{
	return same(&left->fmtid, &right->fmtid) && left->pid == right->pid;
}

static HRESULT WINAPI store_query(IPropertyStore *iface, REFIID iid, void **out)
{
	if (!out)
		return E_POINTER;
	if (same(iid, &IID_IUnknown) || same(iid, &IID_IPropertyStore)) {
		*out = iface;
		return S_OK;
	}
	*out = NULL;
	return E_NOINTERFACE;
}

static ULONG WINAPI static_reference(void *iface) { return 2; }
static ULONG WINAPI static_release(void *iface) { return 1; }

static HRESULT WINAPI store_count(IPropertyStore *iface, DWORD *count)
{
	if (!count)
		return E_POINTER;
	*count = sizeof(device_keys) / sizeof(device_keys[0]);
	return S_OK;
}

static HRESULT WINAPI store_key(IPropertyStore *iface, DWORD index, PROPERTYKEY *key)
{
	if (!key)
		return E_POINTER;
	if (index >= sizeof(device_keys) / sizeof(device_keys[0]))
		return E_INVALIDARG;
	*key = *device_keys[index];
	return S_OK;
}

static HRESULT WINAPI store_value(IPropertyStore *iface, REFPROPERTYKEY key, PROPVARIANT *value)
{
	const struct device *device = OWNER(struct device, store, iface);
	if (!key || !value)
		return E_POINTER;
	memset(value, 0, sizeof(*value));
	const WCHAR *text = NULL;
	if (same_key(key, &PKEY_Device_FriendlyName))
		text = device->name;
	else if (same_key(key, &PKEY_Device_DeviceDesc))
		text = device->description;
	else if (same_key(key, &PKEY_DeviceInterface_FriendlyName))
		text = L"Raven";
	else if (same_key(key, &PKEY_AudioEndpoint_GUID))
		text = device->id + 17;
	if (text) {
		value->vt = VT_LPWSTR;
		value->pwszVal = task_text(text);
		return value->pwszVal ? S_OK : E_OUTOFMEMORY;
	}
	if (same_key(key, &PKEY_AudioEndpoint_FormFactor)) {
		value->vt = VT_UI4;
		value->ulVal = device->form;
	} else if (same_key(key, &PKEY_AudioEndpoint_PhysicalSpeakers) && device->flow == eRender) {
		value->vt = VT_UI4;
		value->ulVal = SPEAKER_FRONT_LEFT | SPEAKER_FRONT_RIGHT;
	} else if (same_key(key, &PKEY_AudioEngine_DeviceFormat)) {
		WAVEFORMATEXTENSIBLE *format = CoTaskMemAlloc(sizeof(*format));
		if (!format)
			return E_OUTOFMEMORY;
		mix_format(format);
		value->vt = VT_BLOB;
		value->blob.cbSize = sizeof(*format);
		value->blob.pBlobData = (BYTE *)format;
	}
	return S_OK;
}

static HRESULT WINAPI store_set(IPropertyStore *iface, REFPROPERTYKEY key, REFPROPVARIANT value) { return STG_E_ACCESSDENIED; }
static HRESULT WINAPI store_commit(IPropertyStore *iface) { return STG_E_ACCESSDENIED; }

static const IPropertyStoreVtbl store_table = {store_query, (void *)static_reference, (void *)static_release, store_count, store_key, store_value,
	store_set, store_commit};

/* ---- The session every stream of the process plays in, and its volume. ---- */

static HRESULT WINAPI session_query(IAudioSessionControl2 *iface, REFIID iid, void **out);
static HRESULT WINAPI simple_query(ISimpleAudioVolume *iface, REFIID iid, void **out);

static LONG streams_started;

static HRESULT WINAPI session_state(IAudioSessionControl2 *iface, AudioSessionState *state)
{
	if (!state)
		return E_POINTER;
	*state = streams_started ? AudioSessionStateActive : AudioSessionStateInactive;
	return S_OK;
}

static HRESULT WINAPI session_name(IAudioSessionControl2 *iface, LPWSTR *name) { return text_out(L"", name); }
static HRESULT WINAPI session_set_name(IAudioSessionControl2 *iface, LPCWSTR name, LPCGUID context) { return S_OK; }
static HRESULT WINAPI session_icon(IAudioSessionControl2 *iface, LPWSTR *path) { return text_out(L"", path); }
static HRESULT WINAPI session_set_icon(IAudioSessionControl2 *iface, LPCWSTR path, LPCGUID context) { return S_OK; }

static HRESULT WINAPI session_grouping(IAudioSessionControl2 *iface, GUID *grouping)
{
	if (!grouping)
		return E_POINTER;
	memset(grouping, 0, sizeof(*grouping));
	return S_OK;
}

static HRESULT WINAPI session_set_grouping(IAudioSessionControl2 *iface, LPCGUID grouping, LPCGUID context) { return S_OK; }

static HRESULT WINAPI session_events(IAudioSessionControl2 *iface, IAudioSessionEvents *events)
{
	return events ? S_OK : E_POINTER;
}

static HRESULT WINAPI session_identifier(IAudioSessionControl2 *iface, LPWSTR *identifier)
{
	return text_out(render_id, identifier);
}

static HRESULT WINAPI session_process(IAudioSessionControl2 *iface, DWORD *process)
{
	if (!process)
		return E_POINTER;
	*process = GetCurrentProcessId();
	return S_OK;
}

static HRESULT WINAPI session_system(IAudioSessionControl2 *iface) { return S_FALSE; }
static HRESULT WINAPI session_ducking(IAudioSessionControl2 *iface, BOOL optout) { return S_OK; }

static IAudioSessionControl2Vtbl session_table = {session_query, (void *)static_reference, (void *)static_release, session_state,
	session_name, session_set_name, session_icon, session_set_icon, session_grouping, session_set_grouping, session_events, session_events,
	session_identifier, session_identifier, session_process, session_system, session_ducking};
static IAudioSessionControl2 session = {&session_table};

static HRESULT WINAPI session_query(IAudioSessionControl2 *iface, REFIID iid, void **out)
{
	if (!out)
		return E_POINTER;
	if (same(iid, &IID_IUnknown) || same(iid, &IID_IAudioSessionControl) || same(iid, &IID_IAudioSessionControl2)) {
		*out = iface;
		return S_OK;
	}
	*out = NULL;
	return E_NOINTERFACE;
}

static HRESULT WINAPI simple_set(ISimpleAudioVolume *iface, float level, LPCGUID context)
{
	if (!(level >= 0.0f && level <= 1.0f))
		return E_INVALIDARG;
	session_level = level;
	return S_OK;
}

static HRESULT WINAPI simple_get(ISimpleAudioVolume *iface, float *level)
{
	if (!level)
		return E_POINTER;
	*level = session_level;
	return S_OK;
}

static HRESULT WINAPI simple_set_mute(ISimpleAudioVolume *iface, BOOL mute, LPCGUID context)
{
	session_muted = mute;
	return S_OK;
}

static HRESULT WINAPI simple_get_mute(ISimpleAudioVolume *iface, BOOL *mute)
{
	if (!mute)
		return E_POINTER;
	*mute = session_muted;
	return S_OK;
}

static ISimpleAudioVolumeVtbl simple_table = {simple_query, (void *)static_reference, (void *)static_release, simple_set, simple_get,
	simple_set_mute, simple_get_mute};
static ISimpleAudioVolume simple_volume = {&simple_table};

static HRESULT WINAPI simple_query(ISimpleAudioVolume *iface, REFIID iid, void **out)
{
	if (!out)
		return E_POINTER;
	if (same(iid, &IID_IUnknown) || same(iid, &IID_ISimpleAudioVolume)) {
		*out = iface;
		return S_OK;
	}
	*out = NULL;
	return E_NOINTERFACE;
}

static HRESULT WINAPI manager_query(IAudioSessionManager2 *iface, REFIID iid, void **out)
{
	if (!out)
		return E_POINTER;
	if (same(iid, &IID_IUnknown) || same(iid, &IID_IAudioSessionManager) || same(iid, &IID_IAudioSessionManager2)) {
		*out = iface;
		return S_OK;
	}
	*out = NULL;
	return E_NOINTERFACE;
}

static HRESULT WINAPI manager_control(IAudioSessionManager2 *iface, LPCGUID guid, DWORD flags, IAudioSessionControl **out)
{
	if (!out)
		return E_POINTER;
	*out = (IAudioSessionControl *)&session;
	return S_OK;
}

static HRESULT WINAPI manager_volume(IAudioSessionManager2 *iface, LPCGUID guid, DWORD flags, ISimpleAudioVolume **out)
{
	if (!out)
		return E_POINTER;
	*out = &simple_volume;
	return S_OK;
}

static HRESULT WINAPI manager_sessions(IAudioSessionManager2 *iface, IAudioSessionEnumerator **out)
{
	if (out)
		*out = NULL;
	return E_NOTIMPL;
}

static HRESULT WINAPI manager_notification(IAudioSessionManager2 *iface, void *notification)
{
	return notification ? S_OK : E_POINTER;
}

static HRESULT WINAPI manager_duck(IAudioSessionManager2 *iface, LPCWSTR session, IAudioVolumeDuckNotification *notification)
{
	return notification ? S_OK : E_POINTER;
}

static HRESULT WINAPI manager_unduck(IAudioSessionManager2 *iface, IAudioVolumeDuckNotification *notification)
{
	return notification ? S_OK : E_POINTER;
}

static IAudioSessionManager2Vtbl manager_table = {manager_query, (void *)static_reference, (void *)static_release, manager_control,
	manager_volume, manager_sessions, (void *)manager_notification, (void *)manager_notification, manager_duck, manager_unduck};
static IAudioSessionManager2 session_manager = {&manager_table};

/* ---- The endpoint's master volume, in decibels from -96 to 0 or as a scalar. ---- */

static float decibels(float scalar)
{
	/* 20 log10, from the binary exponent and a short series of the mantissa's logarithm, close enough for a volume slider. */
	if (scalar <= 0.0f)
		return -96.0f;
	int exponent = 0;
	while (scalar < 0.5f) {
		scalar *= 2.0f;
		--exponent;
	}
	while (scalar >= 1.0f) {
		scalar *= 0.5f;
		++exponent;
	}
	const float y = (scalar - 1.0f) / (scalar + 1.0f), y2 = y * y;
	const float natural = 2.0f * y * (1.0f + y2 / 3.0f + y2 * y2 / 5.0f + y2 * y2 * y2 / 7.0f) + exponent * 0.69314718f;
	const float result = natural * 8.68588964f;
	return result < -96.0f ? -96.0f : result;
}

static float scalar_of(float level)
{
	/* 10^(dB/20) = e^(dB * ln10 / 20), by halving the exponent until a series converges and squaring back. */
	if (level <= -96.0f)
		return 0.0f;
	float x = level * 0.11512925f;
	int halvings = 0;
	while (x < -0.5f) {
		x *= 0.5f;
		++halvings;
	}
	float result = 1.0f + x + x * x / 2.0f + x * x * x / 6.0f + x * x * x * x / 24.0f;
	while (halvings--)
		result *= result;
	return result > 1.0f ? 1.0f : result;
}

static HRESULT WINAPI endpoint_query(IAudioEndpointVolume *iface, REFIID iid, void **out)
{
	if (!out)
		return E_POINTER;
	if (same(iid, &IID_IUnknown) || same(iid, &IID_IAudioEndpointVolume)) {
		*out = iface;
		return S_OK;
	}
	*out = NULL;
	return E_NOINTERFACE;
}

static HRESULT WINAPI endpoint_notify(IAudioEndpointVolume *iface, IAudioEndpointVolumeCallback *callback)
{
	return callback ? S_OK : E_POINTER;
}

static HRESULT WINAPI endpoint_channels(IAudioEndpointVolume *iface, UINT *count)
{
	if (!count)
		return E_POINTER;
	*count = MIX_CHANNELS;
	return S_OK;
}

static HRESULT WINAPI endpoint_set_level(IAudioEndpointVolume *iface, float level, LPCGUID context)
{
	if (!(level >= -96.0f && level <= 0.0f))
		return E_INVALIDARG;
	endpoint_level = scalar_of(level);
	return S_OK;
}

static HRESULT WINAPI endpoint_set_scalar(IAudioEndpointVolume *iface, float level, LPCGUID context)
{
	if (!(level >= 0.0f && level <= 1.0f))
		return E_INVALIDARG;
	endpoint_level = level;
	return S_OK;
}

static HRESULT WINAPI endpoint_level_db(IAudioEndpointVolume *iface, float *level)
{
	if (!level)
		return E_POINTER;
	*level = decibels(endpoint_level);
	return S_OK;
}

static HRESULT WINAPI endpoint_scalar(IAudioEndpointVolume *iface, float *level)
{
	if (!level)
		return E_POINTER;
	*level = endpoint_level;
	return S_OK;
}

static HRESULT WINAPI endpoint_set_channel_level(IAudioEndpointVolume *iface, UINT channel, float level, LPCGUID context)
{
	return channel < MIX_CHANNELS ? endpoint_set_level(iface, level, context) : E_INVALIDARG;
}

static HRESULT WINAPI endpoint_set_channel_scalar(IAudioEndpointVolume *iface, UINT channel, float level, LPCGUID context)
{
	return channel < MIX_CHANNELS ? endpoint_set_scalar(iface, level, context) : E_INVALIDARG;
}

static HRESULT WINAPI endpoint_channel_level(IAudioEndpointVolume *iface, UINT channel, float *level)
{
	return channel < MIX_CHANNELS ? endpoint_level_db(iface, level) : E_INVALIDARG;
}

static HRESULT WINAPI endpoint_channel_scalar(IAudioEndpointVolume *iface, UINT channel, float *level)
{
	return channel < MIX_CHANNELS ? endpoint_scalar(iface, level) : E_INVALIDARG;
}

static HRESULT WINAPI endpoint_set_mute(IAudioEndpointVolume *iface, BOOL mute, LPCGUID context)
{
	endpoint_muted = mute;
	return S_OK;
}

static HRESULT WINAPI endpoint_mute(IAudioEndpointVolume *iface, BOOL *mute)
{
	if (!mute)
		return E_POINTER;
	*mute = endpoint_muted;
	return S_OK;
}

/* The slider moves in steps of a fiftieth. */
static HRESULT WINAPI endpoint_steps(IAudioEndpointVolume *iface, UINT *step, UINT *count)
{
	if (!step || !count)
		return E_POINTER;
	*count = 51;
	*step = (UINT)(endpoint_level * 50.0f + 0.5f);
	return S_OK;
}

static HRESULT WINAPI endpoint_up(IAudioEndpointVolume *iface, LPCGUID context)
{
	endpoint_level = endpoint_level + 0.02f > 1.0f ? 1.0f : endpoint_level + 0.02f;
	return S_OK;
}

static HRESULT WINAPI endpoint_down(IAudioEndpointVolume *iface, LPCGUID context)
{
	endpoint_level = endpoint_level - 0.02f < 0.0f ? 0.0f : endpoint_level - 0.02f;
	return S_OK;
}

static HRESULT WINAPI endpoint_support(IAudioEndpointVolume *iface, DWORD *mask)
{
	if (!mask)
		return E_POINTER;
	*mask = 0;
	return S_OK;
}

static HRESULT WINAPI endpoint_range(IAudioEndpointVolume *iface, float *minimum, float *maximum, float *increment)
{
	if (!minimum || !maximum || !increment)
		return E_POINTER;
	*minimum = -96.0f;
	*maximum = 0.0f;
	*increment = 0.375f;
	return S_OK;
}

static IAudioEndpointVolumeVtbl endpoint_table = {endpoint_query, (void *)static_reference, (void *)static_release, endpoint_notify,
	endpoint_notify, endpoint_channels, endpoint_set_level, endpoint_set_scalar, endpoint_level_db, endpoint_scalar,
	endpoint_set_channel_level, endpoint_set_channel_scalar, endpoint_channel_level, endpoint_channel_scalar, endpoint_set_mute,
	endpoint_mute, endpoint_steps, endpoint_up, endpoint_down, endpoint_support, endpoint_range};
static IAudioEndpointVolume endpoint_volume = {&endpoint_table};

/* ---- An audio stream. ---- */

/* A buffer handed to the wave output, freed once it has played. */
struct block {
	WAVEHDR header;
	struct block *next;
	UINT32 frames, generation;
};

struct stream {
	IAudioClient3 client;
	IAudioRenderClient render;
	IAudioCaptureClient capture;
	IAudioClock clock;
	IAudioStreamVolume volume;
	LONG references;
	CRITICAL_SECTION lock;
	BOOL initialized, started, closing;
	DWORD flags;
	WAVEFORMATEX *format;
	int kind;
	UINT32 frames, pending, generation;
	UINT64 written, played, speaker, read;
	DWORD last_sample;
	BYTE *staging;
	struct block *blocks;
	float channel_levels[8];
	HANDLE event, wave_event, worker;
	HWAVEOUT wave;
	/* A stream of the microphone: its wave input, the packets of one period it records into, in the order they fill, the one the
	 * program holds from head, and the frames the program released. */
	BOOL input;
	HWAVEIN wave_in;
	WAVEHDR *packets;
	UINT32 packet_count, packet_frames, head;
	UINT64 released;
	/* A stream that has its endpoint for itself. With an event it has a period, and its worker beats once in each (exclusive.inc): the
	 * frames the device took, the silence laid ahead of them, all the wave output played, the last beat and the first after a start, how
	 * far the wave output drifts from the beat, the clock's last answer; of a microphone the packets the program may read, and whether
	 * the one it holds is silence. */
	BOOL exclusive, holds_silence;
	UINT32 period_frames, exposed;
	UINT64 consumed, silence, sounded, told;
	double beat, first_beat, drift;
};

static HRESULT capture_open(struct stream *self);
static void capture_close(struct stream *self);
static UINT32 capture_ready(struct stream *self);

static void stream_reap(struct stream *self)
{
	struct block **link = &self->blocks;
	while (*link) {
		struct block *block = *link;
		if (!(((volatile WAVEHDR *)&block->header)->dwFlags & WHDR_DONE)) {
			link = &block->next;
			continue;
		}
		*link = block->next;
		waveOutUnprepareHeader(self->wave, &block->header, sizeof(block->header));
		if (block->generation == self->generation)
			self->played += block->frames;
		FREE(block);
	}
}

/* The frames the device has taken: the buffers that are done, or where the wave output stands in the buffer that plays, whichever
 * is further. A program that fills what the padding leaves free then writes before the last buffer ends, not after. */
static UINT64 stream_taken(struct stream *self)
{
	stream_reap(self);
	MMTIME time = {TIME_SAMPLES};
	if (waveOutGetPosition(self->wave, &time, sizeof(time)) == MMSYSERR_NOERROR) {
		const DWORD sample = time.wType == TIME_SAMPLES ? time.u.sample : time.u.cb / self->format->nBlockAlign;
		/* The wave output counts in 32 bits: the clock adds what moved since it last asked. */
		self->speaker += (DWORD)(sample - self->last_sample);
		self->sounded += (DWORD)(sample - self->last_sample);
		self->last_sample = sample;
	}
	if (self->speaker > self->written)
		self->speaker = self->written;
	return self->speaker > self->played ? self->speaker : self->played;
}

/* The frames the program has written that the engine has not read yet. While the stream runs, the engine reads three periods ahead of
 * the speaker: the sound server holds them, so its own cycle, which differs from the program's period, does not find it short when the
 * program keeps only a period or two written, as XAudio2 does. The last frame stays unread until it is heard, so a padding of 0 still
 * means everything played. What was read stays read. The clock still follows the speaker.
 * shortcut: a Stop pauses with up to three periods read but not heard; they play after the next Start, or a Reset drops them. Let a Stop
 * play them out first when a program needs that. */
static UINT32 stream_padding(struct stream *self)
{
	if (self->period_frames)
		return (UINT32)(self->written - self->consumed);
	const UINT64 heard = stream_taken(self);
	UINT64 read = heard;
	if (self->started)
		read += 3 * (UINT64)PERIOD * self->format->nSamplesPerSec / 10000000;
	if (read >= self->written)
		read = heard >= self->written ? self->written : self->written - 1;
	if (read > self->read)
		self->read = read;
	return (UINT32)(self->written - self->read);
}

#include "exclusive.inc"

/* While the stream lives: buffers that played are freed, and a stream driven by an event is told every period that it may write. */
static DWORD WINAPI stream_worker(void *parameter)
{
	struct stream *self = parameter;
	/* A microphone's stream tells the program each time a packet is filled. */
	while (self->input) {
		WaitForSingleObject(self->wave_event, INFINITE);
		EnterCriticalSection(&self->lock);
		const BOOL closing = self->closing;
		if (self->started && self->event && capture_ready(self))
			SetEvent(self->event);
		LeaveCriticalSection(&self->lock);
		if (closing)
			return 0;
	}
	/* The wave output's event can come just before or after a period ends: the program is told once for each period, not for both. */
	DWORD due = GetTickCount() + PERIOD / 10000;
	for (;;) {
		const LONG left = (LONG)(due - GetTickCount());
		WaitForSingleObject(self->wave_event, left > 0 ? (DWORD)left : 0);
		const BOOL period = (LONG)(GetTickCount() - due) >= 0;
		if (period)
			due = (LONG)(GetTickCount() - due) > PERIOD / 10000 ? GetTickCount() + PERIOD / 10000 : due + PERIOD / 10000;
		EnterCriticalSection(&self->lock);
		const BOOL closing = self->closing;
		stream_reap(self);
		if (period && self->started && self->event)
			SetEvent(self->event);
		LeaveCriticalSection(&self->lock);
		if (closing)
			return 0;
	}
}

static float stream_level(struct stream *self, UINT32 channel)
{
	if (session_muted || endpoint_muted)
		return 0.0f;
	return session_level * endpoint_level * self->channel_levels[channel];
}

/* The frames of the staging buffer at their volume, into a buffer of the wave output. */
static void scale_into(struct stream *self, BYTE *to, const BYTE *from, UINT32 frames)
{
	const UINT32 channels = self->format->nChannels, size = frames * self->format->nBlockAlign;
	BOOL whole = TRUE;
	for (UINT32 channel = 0; channel < channels; ++channel)
		if (stream_level(self, channel) != 1.0f)
			whole = FALSE;
	memcpy(to, from, size);
	if (whole)
		return;
	for (UINT32 frame = 0; frame < frames; ++frame)
		for (UINT32 channel = 0; channel < channels; ++channel) {
			const float level = stream_level(self, channel);
			const UINT32 index = frame * channels + channel;
			switch (self->kind) {
			case SAMPLE_FLOAT:
				((float *)to)[index] *= level;
				break;
			case SAMPLE_S16:
				((short *)to)[index] = (short)(((short *)to)[index] * level);
				break;
			case SAMPLE_S32:
				((int *)to)[index] = (int)((float)((int *)to)[index] * level);
				break;
			case SAMPLE_U8:
				to[index] = (BYTE)(128 + (int)((to[index] - 128) * level));
				break;
			case SAMPLE_S24: {
				BYTE *sample = to + index * 3;
				int value = (int)((unsigned)sample[0] << 8 | (unsigned)sample[1] << 16 | (unsigned)sample[2] << 24) >> 8;
				value = (int)(value * level);
				sample[0] = (BYTE)value;
				sample[1] = (BYTE)(value >> 8);
				sample[2] = (BYTE)(value >> 16);
				break;
			}
			}
		}
}

static void stream_close(struct stream *self)
{
	if (self->worker) {
		EnterCriticalSection(&self->lock);
		self->closing = TRUE;
		LeaveCriticalSection(&self->lock);
		SetEvent(self->wave_event);
		WaitForSingleObject(self->worker, INFINITE);
		CloseHandle(self->worker);
	}
	if (self->wave) {
		waveOutReset(self->wave);
		stream_reap(self);
		waveOutClose(self->wave);
	}
	capture_close(self);
	if (self->wave_event)
		CloseHandle(self->wave_event);
	if (self->exclusive)
		InterlockedExchange(exclusive_held + (self->input ? 1 : 0), 0);
	self->exclusive = FALSE;
	FREE(self->staging);
	FREE(self->format);
}

static HRESULT WINAPI client_query(IAudioClient3 *iface, REFIID iid, void **out)
{
	struct stream *self = OWNER(struct stream, client, iface);
	if (!out)
		return E_POINTER;
	if (same(iid, &IID_IUnknown) || same(iid, &IID_IAudioClient) || same(iid, &IID_IAudioClient2) || same(iid, &IID_IAudioClient3))
		*out = &self->client;
	else {
		*out = NULL;
		return E_NOINTERFACE;
	}
	InterlockedIncrement(&self->references);
	return S_OK;
}

static ULONG WINAPI client_reference(IAudioClient3 *iface)
{
	return InterlockedIncrement(&OWNER(struct stream, client, iface)->references);
}

static ULONG WINAPI client_release(IAudioClient3 *iface)
{
	struct stream *self = OWNER(struct stream, client, iface);
	const LONG left = InterlockedDecrement(&self->references);
	if (!left) {
		if (self->started)
			InterlockedDecrement(&streams_started);
		stream_close(self);
		DeleteCriticalSection(&self->lock);
		FREE(self);
		InterlockedDecrement(&objects);
	}
	return left;
}

static HRESULT open_stream(struct stream *self, DWORD flags, REFERENCE_TIME duration, const WAVEFORMATEX *format)
{
	const int kind = sample_kind(format);
	if (kind < 0)
		return E_UNSUPPORTED_FORMAT;
	if (flags & STREAM_LOOPBACK)
		return E_WRONG_ENDPOINT_TYPE;
	/* A minute is more than a program asks for, and keeps the count of frames in 32 bits. */
	if (duration < 0 || duration > 600000000)
		return E_INVALIDARG;
	const UINT32 size = format_size(format);
	self->format = ALLOC(size);
	if (!self->format)
		return E_OUTOFMEMORY;
	memcpy(self->format, format, size);
	self->format->cbSize = (WORD)(size - sizeof(WAVEFORMATEX));
	self->kind = kind;
	self->flags = flags;
	/* The buffer holds what was asked for, and at least two periods; one of an exclusive stream with an event is a period. */
	if (duration < 2 * PERIOD && !self->period_frames)
		duration = 2 * PERIOD;
	self->frames = self->period_frames ? self->period_frames : (UINT32)((duration * format->nSamplesPerSec + 9999999) / 10000000);
	const LPTHREAD_START_ROUTINE worker = self->period_frames ? exclusive_worker : stream_worker;
	self->wave_event = CreateEventW(NULL, FALSE, FALSE, NULL);
	if (!self->wave_event)
		return E_OUTOFMEMORY;
	if (self->input) {
		/* What a beat hands over when the wave input has nothing yet. */
		if (self->period_frames && !(self->staging = ALLOC((SIZE_T)self->frames * format->nBlockAlign)))
			return E_OUTOFMEMORY;
		if (self->period_frames && kind == SAMPLE_U8)
			memset(self->staging, 0x80, (SIZE_T)self->frames * format->nBlockAlign);
		const HRESULT opened = capture_open(self);
		if (FAILED(opened))
			return opened;
		self->worker = CreateThread(NULL, 0, worker, self, 0, NULL);
		if (!self->worker)
			return E_OUTOFMEMORY;
		self->initialized = TRUE;
		return S_OK;
	}
	self->staging = ALLOC((SIZE_T)self->frames * format->nBlockAlign);
	if (!self->staging)
		return E_OUTOFMEMORY;
	/* The wave output takes what the format describes; an extensible format is handed over as it is. */
	if (waveOutOpen(&self->wave, WAVE_MAPPER, format, (DWORD_PTR)self->wave_event, 0, CALLBACK_EVENT) != MMSYSERR_NOERROR) {
		self->wave = NULL;
		return E_UNSUPPORTED_FORMAT;
	}
	waveOutPause(self->wave);
	self->worker = CreateThread(NULL, 0, worker, self, 0, NULL);
	if (!self->worker)
		return E_OUTOFMEMORY;
	self->initialized = TRUE;
	return S_OK;
}

static HRESULT WINAPI client_initialize(IAudioClient3 *iface, AUDCLNT_SHAREMODE mode, DWORD flags, REFERENCE_TIME duration,
	REFERENCE_TIME periodicity, const WAVEFORMATEX *format, LPCGUID session_guid)
{
	struct stream *self = OWNER(struct stream, client, iface);
	if (!format)
		return E_POINTER;
	if ((mode != AUDCLNT_SHAREMODE_SHARED && mode != AUDCLNT_SHAREMODE_EXCLUSIVE) || duration < 0 || periodicity < 0)
		return E_INVALIDARG;
	EnterCriticalSection(&self->lock);
	HRESULT result = E_ALREADY_INITIALIZED;
	if (!self->initialized) {
		result = S_OK;
		self->period_frames = 0;
		if (mode == AUDCLNT_SHAREMODE_EXCLUSIVE && SUCCEEDED(result = exclusive_sizes(self, flags, duration, periodicity, format))) {
			/* One program has the endpoint at a time. */
			if (InterlockedCompareExchange(exclusive_held + (self->input ? 1 : 0), 1, 0))
				result = E_DEVICE_IN_USE;
			else
				self->exclusive = TRUE;
		}
		if (SUCCEEDED(result))
			result = open_stream(self, flags, duration, format);
		if (FAILED(result))
			stream_close(self), self->worker = NULL, self->wave = NULL, self->wave_event = NULL, self->staging = NULL, self->format = NULL,
				self->wave_in = NULL, self->packets = NULL;
	}
	LeaveCriticalSection(&self->lock);
	return result;
}

static HRESULT WINAPI client_buffer_size(IAudioClient3 *iface, UINT32 *frames)
{
	struct stream *self = OWNER(struct stream, client, iface);
	if (!frames)
		return E_POINTER;
	if (!self->initialized)
		return E_NOT_INITIALIZED;
	*frames = self->frames;
	return S_OK;
}

/* The latency is what the wave output keeps ahead of the speaker and one period of the engine. */
static HRESULT WINAPI client_latency(IAudioClient3 *iface, REFERENCE_TIME *latency)
{
	struct stream *self = OWNER(struct stream, client, iface);
	if (!latency)
		return E_POINTER;
	if (!self->initialized)
		return E_NOT_INITIALIZED;
	*latency = self->period_frames ? (REFERENCE_TIME)(lead_frames(self) + self->period_frames) * 10000000 / self->format->nSamplesPerSec :
		10000000 / AHEAD_DIVISOR + PERIOD;
	return S_OK;
}

static HRESULT WINAPI client_padding(IAudioClient3 *iface, UINT32 *padding)
{
	struct stream *self = OWNER(struct stream, client, iface);
	if (!padding)
		return E_POINTER;
	if (!self->initialized)
		return E_NOT_INITIALIZED;
	EnterCriticalSection(&self->lock);
	*padding = self->input ? capture_ready(self) : stream_padding(self);
	LeaveCriticalSection(&self->lock);
	return S_OK;
}

static HRESULT WINAPI client_supported(IAudioClient3 *iface, AUDCLNT_SHAREMODE mode, const WAVEFORMATEX *format, WAVEFORMATEX **closest)
{
	if (!format)
		return E_POINTER;
	if (closest)
		*closest = NULL;
	if (mode == AUDCLNT_SHAREMODE_SHARED && !closest)
		return E_POINTER;
	if (mode != AUDCLNT_SHAREMODE_SHARED && mode != AUDCLNT_SHAREMODE_EXCLUSIVE)
		return E_INVALIDARG;
	/* A device that is one program's own takes a format or does not: there is no closest one. */
	if (mode == AUDCLNT_SHAREMODE_EXCLUSIVE)
		return sample_kind(format) >= 0 && device_rate(format->nSamplesPerSec) ? S_OK : E_UNSUPPORTED_FORMAT;
	if (sample_kind(format) >= 0)
		return S_OK;
	/* A format the device cannot play: the mix format is the closest one. */
	WAVEFORMATEXTENSIBLE *nearest = CoTaskMemAlloc(sizeof(*nearest));
	if (!nearest)
		return E_OUTOFMEMORY;
	mix_format(nearest);
	*closest = &nearest->Format;
	return S_FALSE;
}

static HRESULT WINAPI client_mix_format(IAudioClient3 *iface, WAVEFORMATEX **format)
{
	if (!format)
		return E_POINTER;
	WAVEFORMATEXTENSIBLE *mix = CoTaskMemAlloc(sizeof(*mix));
	if (!mix)
		return E_OUTOFMEMORY;
	mix_format(mix);
	*format = &mix->Format;
	return S_OK;
}

static HRESULT WINAPI client_period(IAudioClient3 *iface, REFERENCE_TIME *period, REFERENCE_TIME *minimum)
{
	if (!period && !minimum)
		return E_POINTER;
	if (period)
		*period = PERIOD;
	if (minimum)
		*minimum = MIN_PERIOD;
	return S_OK;
}

static HRESULT WINAPI client_start(IAudioClient3 *iface)
{
	struct stream *self = OWNER(struct stream, client, iface);
	EnterCriticalSection(&self->lock);
	HRESULT result = S_OK;
	if (!self->initialized)
		result = E_NOT_INITIALIZED;
	else if (self->started)
		result = E_NOT_STOPPED;
	else if ((self->flags & STREAM_EVENTS) && !self->event)
		result = E_EVENTHANDLE_NOT_SET;
	else {
		self->started = TRUE;
		InterlockedIncrement(&streams_started);
		if (self->input)
			waveInStart(self->wave_in);
		else
			waveOutRestart(self->wave);
		/* A device's first event comes once it took the buffer written before the start. */
		self->beat = beat_now();
		self->first_beat = self->beat + (self->period_frames ? beat_length(self) / 2.0 : 0.0);
		if (self->period_frames)
			SetEvent(self->wave_event);
		else if (self->event)
			SetEvent(self->event);
	}
	LeaveCriticalSection(&self->lock);
	return result;
}

static HRESULT WINAPI client_stop(IAudioClient3 *iface)
{
	struct stream *self = OWNER(struct stream, client, iface);
	EnterCriticalSection(&self->lock);
	HRESULT result = S_OK;
	if (!self->initialized)
		result = E_NOT_INITIALIZED;
	else if (!self->started)
		result = S_FALSE;
	else {
		/* What the engine read ahead while the stream ran stays read. */
		if (self->period_frames)
			self->consumed = self->written;
		else if (!self->input)
			stream_padding(self);
		self->started = FALSE;
		InterlockedDecrement(&streams_started);
		if (self->input)
			waveInStop(self->wave_in);
		else
			waveOutPause(self->wave);
	}
	LeaveCriticalSection(&self->lock);
	return result;
}

/* A stopped stream drops what it holds and its clock starts again from zero. */
static HRESULT WINAPI client_reset(IAudioClient3 *iface)
{
	struct stream *self = OWNER(struct stream, client, iface);
	EnterCriticalSection(&self->lock);
	HRESULT result = S_OK;
	if (!self->initialized)
		result = E_NOT_INITIALIZED;
	else if (self->started)
		result = E_NOT_STOPPED;
	else if (self->pending)
		result = E_BUFFER_PENDING;
	else if (self->input) {
		/* What was recorded and not read goes, and every packet waits to be filled again. */
		waveInReset(self->wave_in);
		for (UINT32 index = 0; index < self->packet_count; ++index)
			waveInAddBuffer(self->wave_in, self->packets + index, sizeof(WAVEHDR));
		self->head = 0;
		self->released = 0;
		self->exposed = 0;
	} else {
		++self->generation;
		waveOutReset(self->wave);
		waveOutPause(self->wave);
		self->written = self->played = self->speaker = self->read = 0;
		self->last_sample = 0;
		self->consumed = self->silence = self->sounded = self->told = 0;
		self->drift = 0.0;
	}
	LeaveCriticalSection(&self->lock);
	return result;
}

static HRESULT WINAPI client_event(IAudioClient3 *iface, HANDLE event)
{
	struct stream *self = OWNER(struct stream, client, iface);
	if (!event)
		return E_INVALIDARG;
	if (!self->initialized)
		return E_NOT_INITIALIZED;
	if (!(self->flags & STREAM_EVENTS))
		return E_EVENTHANDLE_NOT_EXPECTED;
	EnterCriticalSection(&self->lock);
	self->event = event;
	LeaveCriticalSection(&self->lock);
	return S_OK;
}

static HRESULT WINAPI client_service(IAudioClient3 *iface, REFIID iid, void **out)
{
	struct stream *self = OWNER(struct stream, client, iface);
	if (!out)
		return E_POINTER;
	*out = NULL;
	if (!self->initialized)
		return E_NOT_INITIALIZED;
	if (same(iid, self->input ? &IID_IAudioRenderClient : &IID_IAudioCaptureClient))
		return E_WRONG_ENDPOINT_TYPE;
	if (same(iid, &IID_IAudioRenderClient))
		*out = &self->render;
	else if (same(iid, &IID_IAudioCaptureClient))
		*out = &self->capture;
	else if (same(iid, &IID_IAudioClock))
		*out = &self->clock;
	else if (same(iid, &IID_IAudioStreamVolume))
		*out = &self->volume;
	else if (same(iid, &IID_IAudioSessionControl))
		*out = &session;
	else if (same(iid, &IID_ISimpleAudioVolume))
		*out = &simple_volume;
	else
		return E_NOINTERFACE;
	if (*out != &session && *out != &simple_volume)
		InterlockedIncrement(&self->references);
	return S_OK;
}

static HRESULT WINAPI client_offload(IAudioClient3 *iface, AUDIO_STREAM_CATEGORY category, BOOL *capable)
{
	if (!capable)
		return E_POINTER;
	*capable = FALSE;
	return S_OK;
}

static HRESULT WINAPI client_properties(IAudioClient3 *iface, const AudioClientProperties *properties)
{
	return properties ? S_OK : E_POINTER;
}

static HRESULT WINAPI client_limits(IAudioClient3 *iface, const WAVEFORMATEX *format, BOOL event, REFERENCE_TIME *minimum,
	REFERENCE_TIME *maximum)
{
	if (!format || !minimum || !maximum)
		return E_POINTER;
	*minimum = MIN_PERIOD;
	*maximum = 20000000;
	return S_OK;
}

static HRESULT WINAPI client_engine_period(IAudioClient3 *iface, const WAVEFORMATEX *format, UINT32 *period, UINT32 *fundamental,
	UINT32 *minimum, UINT32 *maximum)
{
	if (!format || !period || !fundamental || !minimum || !maximum)
		return E_POINTER;
	*period = *minimum = *maximum = format->nSamplesPerSec / 100;
	*fundamental = format->nSamplesPerSec / 100;
	return S_OK;
}

static HRESULT WINAPI client_current_period(IAudioClient3 *iface, WAVEFORMATEX **format, UINT32 *period)
{
	if (!format || !period)
		return E_POINTER;
	const HRESULT result = client_mix_format(iface, format);
	*period = MIX_RATE / 100;
	return result;
}

static HRESULT WINAPI client_shared(IAudioClient3 *iface, DWORD flags, UINT32 period, const WAVEFORMATEX *format, LPCGUID session_guid)
{
	if (!format)
		return E_POINTER;
	if (period != format->nSamplesPerSec / 100)
		return E_INVALID_DEVICE_PERIOD;
	return client_initialize(iface, AUDCLNT_SHAREMODE_SHARED, flags, 0, 0, format, session_guid);
}

static IAudioClient3Vtbl client_table = {client_query, client_reference, client_release, client_initialize, client_buffer_size,
	client_latency, client_padding, client_supported, client_mix_format, client_period, client_start, client_stop, client_reset,
	client_event, client_service, client_offload, client_properties, client_limits, client_engine_period, client_current_period,
	client_shared};

/* The interfaces a stream hands out through GetService share its reference count. */
#define STREAM_UNKNOWN(prefix, member, type) \
	static HRESULT WINAPI prefix##_query(type *iface, REFIID iid, void **out) \
	{ \
		struct stream *self = OWNER(struct stream, member, iface); \
		if (!out) \
			return E_POINTER; \
		if (same(iid, &IID_IUnknown) || same(iid, &IID_##type)) { \
			*out = iface; \
			InterlockedIncrement(&self->references); \
			return S_OK; \
		} \
		*out = NULL; \
		return E_NOINTERFACE; \
	} \
	static ULONG WINAPI prefix##_reference(type *iface) { return client_reference(&OWNER(struct stream, member, iface)->client); } \
	static ULONG WINAPI prefix##_release(type *iface) { return client_release(&OWNER(struct stream, member, iface)->client); }

STREAM_UNKNOWN(render, render, IAudioRenderClient)
STREAM_UNKNOWN(clock, clock, IAudioClock)
STREAM_UNKNOWN(levels, volume, IAudioStreamVolume)
STREAM_UNKNOWN(capture, capture, IAudioCaptureClient)

static HRESULT WINAPI render_buffer(IAudioRenderClient *iface, UINT32 frames, BYTE **data)
{
	struct stream *self = OWNER(struct stream, render, iface);
	if (!data)
		return E_POINTER;
	*data = NULL;
	EnterCriticalSection(&self->lock);
	HRESULT result = S_OK;
	stream_reap(self);
	if (self->pending)
		result = E_OUT_OF_ORDER;
	else if (self->period_frames && frames && frames != self->frames)
		result = E_BUFFER_SIZE_ERROR;
	/* The device plays one buffer while the program writes the other. */
	else if (self->period_frames ? stream_padding(self) > self->frames : frames > self->frames - stream_padding(self))
		result = E_BUFFER_TOO_LARGE;
	else if (frames) {
		self->pending = frames;
		*data = self->staging;
	}
	LeaveCriticalSection(&self->lock);
	return result;
}

/* Hands frames to the wave output, at the stream's volume, or silence without any. */
static HRESULT queue_block(struct stream *self, const BYTE *from, UINT32 frames)
{
	const UINT32 size = frames * self->format->nBlockAlign;
	struct block *block = ALLOC(sizeof(*block) + size);
	if (!block)
		return E_OUTOFMEMORY;
	BYTE *samples = (BYTE *)(block + 1);
	if (from)
		scale_into(self, samples, from, frames);
	else
		memset(samples, self->kind == SAMPLE_U8 ? 0x80 : 0, size);
	block->header.lpData = (LPSTR)samples;
	block->header.dwBufferLength = size;
	block->frames = frames;
	block->generation = self->generation;
	waveOutPrepareHeader(self->wave, &block->header, sizeof(block->header));
	if (waveOutWrite(self->wave, &block->header, sizeof(block->header)) != MMSYSERR_NOERROR) {
		waveOutUnprepareHeader(self->wave, &block->header, sizeof(block->header));
		FREE(block);
		return E_OUTOFMEMORY;
	}
	block->next = self->blocks;
	self->blocks = block;
	return S_OK;
}

static HRESULT WINAPI render_commit(IAudioRenderClient *iface, UINT32 frames, DWORD flags)
{
	struct stream *self = OWNER(struct stream, render, iface);
	EnterCriticalSection(&self->lock);
	HRESULT result = S_OK;
	if (frames > self->pending)
		result = self->pending ? E_INVALID_SIZE : E_OUT_OF_ORDER;
	else if (frames) {
		if (self->period_frames)
			lay_silence(self);
		if (SUCCEEDED(result = queue_block(self, flags & AUDCLNT_BUFFERFLAGS_SILENT ? NULL : self->staging, frames)))
			self->written += frames;
	}
	/* A size that is too large leaves the buffer with the program, which may release it again. */
	if (result != E_INVALID_SIZE)
		self->pending = 0;
	LeaveCriticalSection(&self->lock);
	return result;
}

static IAudioRenderClientVtbl render_table = {render_query, render_reference, render_release, render_buffer, render_commit};

/* ---- What a microphone's stream records: packets of one period, filled by the wave input in turn and read in the same order. ---- */

static HRESULT capture_open(struct stream *self)
{
	const WAVEFORMATEX *format = self->format;
	self->packet_frames = self->period_frames ? self->period_frames : format->nSamplesPerSec / (10000000 / PERIOD);
	self->packet_count = self->frames / self->packet_frames;
	if (self->packet_count < 2)
		self->packet_count = 2;
	/* The beats of an exclusive stream leave the wave input some packets it can be late by. */
	if (self->period_frames)
		self->packet_count = 8;
	else
		self->frames = self->packet_count * self->packet_frames;
	const UINT32 size = self->packet_frames * format->nBlockAlign;
	self->packets = ALLOC((SIZE_T)self->packet_count * (sizeof(WAVEHDR) + size));
	if (!self->packets)
		return E_OUTOFMEMORY;
	if (waveInOpen(&self->wave_in, WAVE_MAPPER, format, (DWORD_PTR)self->wave_event, 0, CALLBACK_EVENT) != MMSYSERR_NOERROR) {
		self->wave_in = NULL;
		return E_UNSUPPORTED_FORMAT;
	}
	BYTE *samples = (BYTE *)(self->packets + self->packet_count);
	for (UINT32 index = 0; index < self->packet_count; ++index) {
		WAVEHDR *packet = self->packets + index;
		packet->lpData = (LPSTR)(samples + (SIZE_T)index * size);
		packet->dwBufferLength = size;
		if (waveInPrepareHeader(self->wave_in, packet, sizeof(*packet)) != MMSYSERR_NOERROR ||
			waveInAddBuffer(self->wave_in, packet, sizeof(*packet)) != MMSYSERR_NOERROR)
			return E_OUTOFMEMORY;
	}
	return S_OK;
}

static void capture_close(struct stream *self)
{
	if (self->wave_in) {
		waveInReset(self->wave_in);
		for (UINT32 index = 0; index < self->packet_count; ++index)
			waveInUnprepareHeader(self->wave_in, self->packets + index, sizeof(WAVEHDR));
		waveInClose(self->wave_in);
	}
	FREE(self->packets);
}

/* The frames of a packet the wave input has handed back, or none while it is still being filled. */
static UINT32 capture_frames(struct stream *self, UINT32 index)
{
	const volatile WAVEHDR *packet = self->packets + index;
	if (!(packet->dwFlags & WHDR_DONE))
		return 0;
	return packet->dwBytesRecorded / self->format->nBlockAlign;
}

/* The frames recorded and not yet released: the packets handed back, from the one the program reads next. */
static UINT32 capture_ready(struct stream *self)
{
	if (self->period_frames)
		return self->exposed * self->packet_frames;
	UINT32 ready = 0;
	for (UINT32 step = 0; step < self->packet_count; ++step) {
		const UINT32 index = (self->head + step) % self->packet_count;
		if (!(((volatile WAVEHDR *)self->packets + index)->dwFlags & WHDR_DONE))
			break;
		ready += capture_frames(self, index);
	}
	return ready;
}

/* The size of the packet the program reads next: a whole period once a beat made one its own. */
static UINT32 next_packet(struct stream *self)
{
	if (self->period_frames)
		return self->exposed ? self->packet_frames : 0;
	return capture_frames(self, self->head);
}

static HRESULT WINAPI capture_buffer(IAudioCaptureClient *iface, BYTE **data, UINT32 *frames, DWORD *flags, UINT64 *position,
	UINT64 *counter)
{
	struct stream *self = OWNER(struct stream, capture, iface);
	if (!data || !frames || !flags)
		return E_POINTER;
	*data = NULL;
	*frames = 0;
	*flags = 0;
	EnterCriticalSection(&self->lock);
	HRESULT result = S_OK;
	if (self->pending)
		result = E_OUT_OF_ORDER;
	else if (!(*frames = next_packet(self)))
		result = S_BUFFER_EMPTY;
	else {
		self->holds_silence = !capture_frames(self, self->head);
		*data = self->holds_silence ? self->staging : (BYTE *)self->packets[self->head].lpData;
		if (self->holds_silence)
			*flags = AUDCLNT_BUFFERFLAGS_SILENT;
		self->pending = *frames;
		if (position)
			*position = self->released;
		if (counter) {
			LARGE_INTEGER now, frequency;
			QueryPerformanceCounter(&now);
			QueryPerformanceFrequency(&frequency);
			*counter = (UINT64)((double)now.QuadPart * 10000000.0 / (double)frequency.QuadPart);
		}
	}
	LeaveCriticalSection(&self->lock);
	return result;
}

/* A packet released whole goes back to the wave input to be filled again; none released leaves it to be read once more. */
static HRESULT WINAPI capture_done(IAudioCaptureClient *iface, UINT32 frames)
{
	struct stream *self = OWNER(struct stream, capture, iface);
	EnterCriticalSection(&self->lock);
	HRESULT result = S_OK;
	if (!self->pending)
		result = frames ? E_OUT_OF_ORDER : S_OK;
	else if (frames && frames != self->pending)
		result = E_INVALID_SIZE;
	else {
		if (frames) {
			if (!self->holds_silence) {
				WAVEHDR *packet = self->packets + self->head;
				waveInAddBuffer(self->wave_in, packet, sizeof(*packet));
				self->head = (self->head + 1) % self->packet_count;
			}
			if (self->exposed)
				--self->exposed;
			self->released += frames;
		}
		self->pending = 0;
	}
	LeaveCriticalSection(&self->lock);
	return result;
}

static HRESULT WINAPI capture_packet_size(IAudioCaptureClient *iface, UINT32 *frames)
{
	struct stream *self = OWNER(struct stream, capture, iface);
	if (!frames)
		return E_POINTER;
	EnterCriticalSection(&self->lock);
	*frames = next_packet(self);
	LeaveCriticalSection(&self->lock);
	return S_OK;
}

static IAudioCaptureClientVtbl capture_table = {capture_query, capture_reference, capture_release, capture_buffer,
	capture_done, capture_packet_size};

/* The clock counts bytes of the stream's format, and stands where the wave output says the speaker is. */
static HRESULT WINAPI clock_frequency(IAudioClock *iface, UINT64 *frequency)
{
	struct stream *self = OWNER(struct stream, clock, iface);
	if (!frequency)
		return E_POINTER;
	*frequency = (UINT64)self->format->nSamplesPerSec * self->format->nBlockAlign;
	return S_OK;
}

static HRESULT WINAPI clock_position(IAudioClock *iface, UINT64 *position, UINT64 *counter)
{
	struct stream *self = OWNER(struct stream, clock, iface);
	if (!position)
		return E_POINTER;
	EnterCriticalSection(&self->lock);
	if (self->input)
		*position = (self->released + capture_ready(self)) * self->format->nBlockAlign;
	else if (self->period_frames)
		*position = beat_position(self) * self->format->nBlockAlign;
	else {
		stream_taken(self);
		*position = self->speaker * self->format->nBlockAlign;
	}
	LeaveCriticalSection(&self->lock);
	if (counter) {
		LARGE_INTEGER now, frequency;
		QueryPerformanceCounter(&now);
		QueryPerformanceFrequency(&frequency);
		*counter = (UINT64)((double)now.QuadPart * 10000000.0 / (double)frequency.QuadPart);
	}
	return S_OK;
}

static HRESULT WINAPI clock_characteristics(IAudioClock *iface, DWORD *characteristics)
{
	if (!characteristics)
		return E_POINTER;
	*characteristics = 0;
	return S_OK;
}

static IAudioClockVtbl clock_table = {clock_query, clock_reference, clock_release, clock_frequency, clock_position, clock_characteristics};

static HRESULT WINAPI levels_count(IAudioStreamVolume *iface, UINT32 *count)
{
	struct stream *self = OWNER(struct stream, volume, iface);
	if (!count)
		return E_POINTER;
	*count = self->format->nChannels;
	return S_OK;
}

static HRESULT WINAPI levels_set(IAudioStreamVolume *iface, UINT32 channel, const float level)
{
	struct stream *self = OWNER(struct stream, volume, iface);
	if (channel >= self->format->nChannels || !(level >= 0.0f && level <= 1.0f))
		return E_INVALIDARG;
	self->channel_levels[channel] = level;
	return S_OK;
}

static HRESULT WINAPI levels_get(IAudioStreamVolume *iface, UINT32 channel, float *level)
{
	struct stream *self = OWNER(struct stream, volume, iface);
	if (!level)
		return E_POINTER;
	if (channel >= self->format->nChannels)
		return E_INVALIDARG;
	*level = self->channel_levels[channel];
	return S_OK;
}

static HRESULT WINAPI levels_set_all(IAudioStreamVolume *iface, UINT32 count, const float *levels)
{
	struct stream *self = OWNER(struct stream, volume, iface);
	if (!levels)
		return E_POINTER;
	if (count != self->format->nChannels)
		return E_INVALIDARG;
	for (UINT32 channel = 0; channel < count; ++channel)
		if (!(levels[channel] >= 0.0f && levels[channel] <= 1.0f))
			return E_INVALIDARG;
	for (UINT32 channel = 0; channel < count; ++channel)
		self->channel_levels[channel] = levels[channel];
	return S_OK;
}

static HRESULT WINAPI levels_get_all(IAudioStreamVolume *iface, UINT32 count, float *levels)
{
	struct stream *self = OWNER(struct stream, volume, iface);
	if (!levels)
		return E_POINTER;
	if (count != self->format->nChannels)
		return E_INVALIDARG;
	for (UINT32 channel = 0; channel < count; ++channel)
		levels[channel] = self->channel_levels[channel];
	return S_OK;
}

static IAudioStreamVolumeVtbl levels_table = {levels_query, levels_reference, levels_release, levels_count, levels_set, levels_get,
	levels_set_all, levels_get_all};

static HRESULT new_stream(BOOL input, void **out)
{
	struct stream *self = ALLOC(sizeof(*self));
	if (!self)
		return E_OUTOFMEMORY;
	self->input = input;
	self->client.lpVtbl = &client_table;
	self->render.lpVtbl = &render_table;
	self->capture.lpVtbl = &capture_table;
	self->clock.lpVtbl = &clock_table;
	self->volume.lpVtbl = &levels_table;
	self->references = 1;
	for (UINT32 channel = 0; channel < 8; ++channel)
		self->channel_levels[channel] = 1.0f;
	InitializeCriticalSection(&self->lock);
	InterlockedIncrement(&objects);
	*out = &self->client;
	return S_OK;
}

/* ---- The two devices. ---- */

static HRESULT WINAPI device_query(IMMDevice *iface, REFIID iid, void **out);
static HRESULT WINAPI endpoint_flow_query(IMMEndpoint *iface, REFIID iid, void **out);

static HRESULT WINAPI device_activate(IMMDevice *iface, REFIID iid, DWORD context, PROPVARIANT *parameters, void **out)
{
	if (!iid || !out)
		return E_POINTER;
	*out = NULL;
	if (same(iid, &IID_IAudioClient) || same(iid, &IID_IAudioClient2) || same(iid, &IID_IAudioClient3))
		return new_stream(OWNER(struct device, device, iface)->flow == eCapture, out);
	if (same(iid, &IID_IAudioSessionManager) || same(iid, &IID_IAudioSessionManager2)) {
		*out = &session_manager;
		return S_OK;
	}
	if (same(iid, &IID_IAudioEndpointVolume)) {
		*out = &endpoint_volume;
		return S_OK;
	}
	return E_NOINTERFACE;
}

static HRESULT WINAPI device_properties(IMMDevice *iface, DWORD access, IPropertyStore **out)
{
	if (!out)
		return E_POINTER;
	*out = &OWNER(struct device, device, iface)->store;
	return S_OK;
}

static HRESULT WINAPI device_id(IMMDevice *iface, LPWSTR *id) { return text_out(OWNER(struct device, device, iface)->id, id); }

static HRESULT WINAPI device_state(IMMDevice *iface, DWORD *state)
{
	if (!state)
		return E_POINTER;
	*state = DEVICE_STATE_ACTIVE;
	return S_OK;
}

static const IMMDeviceVtbl device_table = {device_query, (void *)static_reference, (void *)static_release, device_activate,
	device_properties, device_id, device_state};

static HRESULT WINAPI endpoint_flow(IMMEndpoint *iface, EDataFlow *flow)
{
	if (!flow)
		return E_POINTER;
	*flow = OWNER(struct device, endpoint, iface)->flow;
	return S_OK;
}

static const IMMEndpointVtbl endpoint_flow_table = {endpoint_flow_query, (void *)static_reference, (void *)static_release, endpoint_flow};

static struct device speakers = {{(IMMDeviceVtbl *)&device_table}, {(IMMEndpointVtbl *)&endpoint_flow_table},
	{(IPropertyStoreVtbl *)&store_table}, eRender, render_id, L"Speakers (Raven)", L"Speakers", Speakers};
static struct device microphone = {{(IMMDeviceVtbl *)&device_table}, {(IMMEndpointVtbl *)&endpoint_flow_table},
	{(IPropertyStoreVtbl *)&store_table}, eCapture, capture_id, L"Microphone (Raven Audio)", L"Microphone", Microphone};

static HRESULT WINAPI device_query(IMMDevice *iface, REFIID iid, void **out)
{
	struct device *self = OWNER(struct device, device, iface);
	if (!out)
		return E_POINTER;
	if (same(iid, &IID_IUnknown) || same(iid, &IID_IMMDevice))
		*out = &self->device;
	else if (same(iid, &IID_IMMEndpoint))
		*out = &self->endpoint;
	else {
		*out = NULL;
		return E_NOINTERFACE;
	}
	return S_OK;
}

static HRESULT WINAPI endpoint_flow_query(IMMEndpoint *iface, REFIID iid, void **out)
{
	return device_query(&OWNER(struct device, endpoint, iface)->device, iid, out);
}

/* ---- The lists of devices: of one flow, of both, or none when no active device is asked for. ---- */

struct list {
	IMMDeviceCollection iface;
	UINT count;
	struct device *items[2];
};

static HRESULT WINAPI list_query(IMMDeviceCollection *iface, REFIID iid, void **out)
{
	if (!out)
		return E_POINTER;
	if (same(iid, &IID_IUnknown) || same(iid, &IID_IMMDeviceCollection)) {
		*out = iface;
		return S_OK;
	}
	*out = NULL;
	return E_NOINTERFACE;
}

static HRESULT WINAPI list_count(IMMDeviceCollection *iface, UINT *count)
{
	if (!count)
		return E_POINTER;
	*count = OWNER(struct list, iface, iface)->count;
	return S_OK;
}

static HRESULT WINAPI list_item(IMMDeviceCollection *iface, UINT index, IMMDevice **device)
{
	const struct list *self = OWNER(struct list, iface, iface);
	if (!device)
		return E_POINTER;
	*device = NULL;
	if (index >= self->count)
		return E_INVALIDARG;
	*device = &self->items[index]->device;
	return S_OK;
}

static const IMMDeviceCollectionVtbl list_table = {list_query, (void *)static_reference, (void *)static_release, list_count, list_item};
static struct list outputs = {{(IMMDeviceCollectionVtbl *)&list_table}, 1, {&speakers}},
	inputs = {{(IMMDeviceCollectionVtbl *)&list_table}, 1, {&microphone}},
	both = {{(IMMDeviceCollectionVtbl *)&list_table}, 2, {&speakers, &microphone}}, nothing = {{(IMMDeviceCollectionVtbl *)&list_table}};

/* ---- The enumerator. ---- */

static HRESULT WINAPI enumerator_query(IMMDeviceEnumerator *iface, REFIID iid, void **out)
{
	if (!out)
		return E_POINTER;
	if (same(iid, &IID_IUnknown) || same(iid, &IID_IMMDeviceEnumerator)) {
		*out = iface;
		return S_OK;
	}
	*out = NULL;
	return E_NOINTERFACE;
}

static HRESULT WINAPI enumerator_list(IMMDeviceEnumerator *iface, EDataFlow flow, DWORD mask, IMMDeviceCollection **out)
{
	if (!out)
		return E_POINTER;
	if ((flow != eRender && flow != eCapture && flow != eAll) || (mask & ~DEVICE_STATEMASK_ALL))
		return E_INVALIDARG;
	*out = !(mask & DEVICE_STATE_ACTIVE) ? &nothing.iface : flow == eRender ? &outputs.iface : flow == eCapture ? &inputs.iface : &both.iface;
	return S_OK;
}

static HRESULT WINAPI enumerator_default(IMMDeviceEnumerator *iface, EDataFlow flow, ERole role, IMMDevice **out)
{
	if (!out)
		return E_POINTER;
	*out = NULL;
	if ((flow != eRender && flow != eCapture) || (unsigned)role > eCommunications)
		return E_INVALIDARG;
	*out = flow == eCapture ? &microphone.device : &speakers.device;
	return S_OK;
}

static HRESULT WINAPI enumerator_device(IMMDeviceEnumerator *iface, LPCWSTR id, IMMDevice **out)
{
	if (!id || !out)
		return E_POINTER;
	*out = NULL;
	if (!lstrcmpW(id, render_id))
		*out = &speakers.device;
	else if (!lstrcmpW(id, capture_id))
		*out = &microphone.device;
	else
		return E_NOT_FOUND;
	return S_OK;
}

static HRESULT WINAPI enumerator_notify(IMMDeviceEnumerator *iface, IMMNotificationClient *client)
{
	return client ? S_OK : E_POINTER;
}

static IMMDeviceEnumeratorVtbl enumerator_table = {enumerator_query, (void *)static_reference, (void *)static_release, enumerator_list,
	enumerator_default, enumerator_device, enumerator_notify, enumerator_notify};
static IMMDeviceEnumerator enumerator = {&enumerator_table};

/* ---- The class factory. ---- */

static HRESULT WINAPI factory_query(IClassFactory *iface, REFIID iid, void **out)
{
	if (!out)
		return E_POINTER;
	if (same(iid, &IID_IUnknown) || same(iid, &IID_IClassFactory)) {
		*out = iface;
		return S_OK;
	}
	*out = NULL;
	return E_NOINTERFACE;
}

static HRESULT WINAPI factory_create(IClassFactory *iface, IUnknown *outer, REFIID iid, void **out)
{
	if (!out)
		return E_POINTER;
	*out = NULL;
	if (outer)
		return CLASS_E_NOAGGREGATION;
	return enumerator_query(&enumerator, iid, out);
}

static HRESULT WINAPI factory_lock(IClassFactory *iface, BOOL lock) { return S_OK; }

static IClassFactoryVtbl factory_table = {factory_query, (void *)static_reference, (void *)static_release, factory_create, factory_lock};
static IClassFactory factory = {&factory_table};

__declspec(dllexport) HRESULT WINAPI DllGetClassObject(REFCLSID clsid, REFIID iid, void **out)
{
	if (!out)
		return E_POINTER;
	*out = NULL;
	if (!same(clsid, &CLSID_RavenMMDeviceEnumerator))
		return CLASS_E_CLASSNOTAVAILABLE;
	return factory_query(&factory, iid, out);
}

/* ---- ActivateAudioInterfaceAsync, by which a program of the Windows Runtime reaches a device's interfaces. ---- */

/* One activation, from the call to the moment the program lets go of the operation it got. The operation holds the handler and
 * the interface it activated until then, so a handler may read the result after it was called. */
struct activation {
	IActivateAudioInterfaceAsyncOperation iface;
	LONG references;
	volatile LONG completed;
	IActivateAudioInterfaceCompletionHandler *handler;
	/* Why no interface is activated, when the path names none or the call brings parameters. */
	HRESULT missing;
	struct device *device;
	IID iid;
	HRESULT result;
	IUnknown *activated;
};

static HRESULT WINAPI activation_query(IActivateAudioInterfaceAsyncOperation *iface, REFIID iid, void **out)
{
	if (!out)
		return E_POINTER;
	*out = NULL;
	if (!same(iid, &IID_IUnknown) && !same(iid, &IID_IActivateAudioInterfaceAsyncOperation) && !same(iid, &IID_IAgileObject))
		return E_NOINTERFACE;
	*out = iface;
	InterlockedIncrement(&OWNER(struct activation, iface, iface)->references);
	return S_OK;
}

static ULONG WINAPI activation_release(IActivateAudioInterfaceAsyncOperation *iface)
{
	struct activation *self = OWNER(struct activation, iface, iface);
	const LONG left = InterlockedDecrement(&self->references);
	if (!left) {
		if (self->activated)
			IUnknown_Release(self->activated);
		IActivateAudioInterfaceCompletionHandler_Release(self->handler);
		FREE(self);
		InterlockedDecrement(&objects);
	}
	return left;
}

static HRESULT WINAPI activation_result(IActivateAudioInterfaceAsyncOperation *iface, HRESULT *result, IUnknown **activated)
{
	struct activation *self = OWNER(struct activation, iface, iface);
	if (!result || !activated)
		return E_POINTER;
	*activated = NULL;
	/* The result is known from the moment the handler is called, and not before. */
	if (!InterlockedCompareExchange(&self->completed, 0, 0))
		return E_ILLEGAL_METHOD_CALL;
	*result = self->result;
	if (self->activated)
		IUnknown_AddRef(*activated = self->activated);
	return S_OK;
}

static ULONG WINAPI activation_reference(IActivateAudioInterfaceAsyncOperation *iface)
{
	return InterlockedIncrement(&OWNER(struct activation, iface, iface)->references);
}

static IActivateAudioInterfaceAsyncOperationVtbl activation_table = {activation_query, activation_reference, activation_release,
	activation_result};

/* The thread Windows 10 calls the handler from: one of the multithreaded apartment's. */
static DWORD WINAPI complete_activation(void *parameter)
{
	struct activation *self = parameter;
	self->result = CoInitializeEx(NULL, COINIT_MULTITHREADED);
	if (SUCCEEDED(self->result)) {
		if (self->device)
			self->result = IMMDevice_Activate(&self->device->device, &self->iid, CLSCTX_ALL, NULL, (void **)&self->activated);
		else
			self->result = self->missing;
		CoUninitialize();
	}
	InterlockedExchange(&self->completed, 1);
	IActivateAudioInterfaceCompletionHandler_ActivateCompleted(self->handler, &self->iface);
	activation_release(&self->iface);
	return 0;
}

/* The endpoint a device interface path names: either one by its identifier or by its path, or the default of a flow by the
 * interface class of that flow alone. A path that names no endpoint gives no device, and the activation ends E_NOT_FOUND. */
static struct device *path_device(const WCHAR *path)
{
	struct device *const endpoints[] = {&speakers, &microphone};
	for (int index = 0; index < 2; ++index)
		if (CompareStringOrdinal(path, -1, endpoints[index]->id, -1, TRUE) == CSTR_EQUAL ||
			endpoint_path_names(path, endpoints[index]->id) ||
			CompareStringOrdinal(path, -1, flow_interface_class(index), -1, TRUE) == CSTR_EQUAL)
			return endpoints[index];
	return NULL;
}

/* Every interface of an endpoint is activated without parameters; a call that brings some gets none of them. */
__declspec(dllexport) HRESULT WINAPI ActivateAudioInterfaceAsync(LPCWSTR path, REFIID iid, PROPVARIANT *parameters,
	IActivateAudioInterfaceCompletionHandler *handler, IActivateAudioInterfaceAsyncOperation **out)
{
	if (!out)
		return E_POINTER;
	*out = NULL;
	if (!path || !iid || !handler)
		return E_INVALIDARG;
	struct activation *self = ALLOC(sizeof(*self));
	if (!self)
		return E_OUTOFMEMORY;
	self->iface.lpVtbl = &activation_table;
	self->references = 2;
	self->handler = handler;
	self->missing = parameters ? E_INVALIDARG : E_NOT_FOUND;
	self->device = parameters ? NULL : path_device(path);
	self->iid = *iid;
	IActivateAudioInterfaceCompletionHandler_AddRef(handler);
	InterlockedIncrement(&objects);
	if (!QueueUserWorkItem(complete_activation, self, WT_EXECUTEDEFAULT)) {
		self->references = 1;
		activation_release(&self->iface);
		return HRESULT_FROM_WIN32(GetLastError());
	}
	*out = &self->iface;
	return S_OK;
}

__declspec(dllexport) HRESULT WINAPI DllCanUnloadNow(void) { return objects ? S_FALSE : S_OK; }

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, void *reserved)
{
	if (reason == DLL_PROCESS_ATTACH)
		DisableThreadLibraryCalls(instance);
	return TRUE;
}
