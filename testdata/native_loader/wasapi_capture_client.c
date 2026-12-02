#define INITGUID
#define CINTERFACE
#define COBJMACROS
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <mmreg.h>
#include <mmdeviceapi.h>
#include <audioclient.h>

/* WASAPI capture as Microsoft documents it: the default capture endpoint is an input device of its own, listed beside the output one;
   its audio client hands out what it recorded packet by packet with IAudioCaptureClient, an empty buffer when there is none yet, a
   second GetBuffer before the release out of order and a release of another size refused, and the render client is the wrong
   endpoint type. The exit code names the first check that failed. */

int raven_entry(void)
{
	IMMDeviceEnumerator *enumerator = NULL;
	IMMDevice *microphone = NULL, *speakers = NULL, *found = NULL;
	IMMEndpoint *endpoint = NULL;
	IMMDeviceCollection *list = NULL;
	IAudioClient *client = NULL;
	IAudioCaptureClient *capture = NULL;
	WAVEFORMATEX *format = NULL;
	WCHAR *microphone_id = NULL, *speakers_id = NULL;
	EDataFlow flow = eRender;
	UINT count = 0;
	if (FAILED(CoInitializeEx(NULL, COINIT_MULTITHREADED)) ||
		FAILED(CoCreateInstance(&CLSID_MMDeviceEnumerator, NULL, CLSCTX_ALL, &IID_IMMDeviceEnumerator, (void **)&enumerator)))
		return 1;
	if (IMMDeviceEnumerator_GetDefaultAudioEndpoint(enumerator, eCapture, eConsole, &microphone) != S_OK || !microphone)
		return 2;
	if (IMMDevice_QueryInterface(microphone, &IID_IMMEndpoint, (void **)&endpoint) != S_OK || IMMEndpoint_GetDataFlow(endpoint, &flow) != S_OK ||
		flow != eCapture)
		return 3;
	if (IMMDeviceEnumerator_GetDefaultAudioEndpoint(enumerator, eRender, eConsole, &speakers) != S_OK ||
		IMMDevice_GetId(microphone, &microphone_id) != S_OK || IMMDevice_GetId(speakers, &speakers_id) != S_OK ||
		!lstrcmpW(microphone_id, speakers_id))
		return 4;
	if (IMMDeviceEnumerator_GetDevice(enumerator, microphone_id, &found) != S_OK || IMMDevice_QueryInterface(found, &IID_IMMEndpoint,
		(void **)&endpoint) != S_OK || IMMEndpoint_GetDataFlow(endpoint, &flow) != S_OK || flow != eCapture)
		return 5;
	if (IMMDeviceEnumerator_EnumAudioEndpoints(enumerator, eCapture, DEVICE_STATE_ACTIVE, &list) != S_OK ||
		IMMDeviceCollection_GetCount(list, &count) != S_OK || count != 1)
		return 6;
	if (IMMDeviceEnumerator_EnumAudioEndpoints(enumerator, eAll, DEVICE_STATE_ACTIVE, &list) != S_OK ||
		IMMDeviceCollection_GetCount(list, &count) != S_OK || count != 2)
		return 7;
	HANDLE ready = CreateEventW(NULL, FALSE, FALSE, NULL);
	if (IMMDevice_Activate(microphone, &IID_IAudioClient, CLSCTX_ALL, NULL, (void **)&client) != S_OK ||
		IAudioClient_GetMixFormat(client, &format) != S_OK ||
		IAudioClient_Initialize(client, AUDCLNT_SHAREMODE_SHARED, AUDCLNT_STREAMFLAGS_EVENTCALLBACK, 0, 0, format, NULL) != S_OK ||
		IAudioClient_SetEventHandle(client, ready) != S_OK)
		return 8;
	void *render = NULL;
	if (IAudioClient_GetService(client, &IID_IAudioRenderClient, &render) != AUDCLNT_E_WRONG_ENDPOINT_TYPE || render)
		return 9;
	if (IAudioClient_GetService(client, &IID_IAudioCaptureClient, (void **)&capture) != S_OK)
		return 10;
	BYTE *data;
	UINT32 frames = 1, packet = 1;
	DWORD flags;
	UINT64 position, counter;
	if (IAudioCaptureClient_GetBuffer(capture, &data, &frames, &flags, NULL, NULL) != AUDCLNT_S_BUFFER_EMPTY || frames ||
		IAudioCaptureClient_GetNextPacketSize(capture, &packet) != S_OK || packet)
		return 11;
	if (IAudioClient_Start(client) != S_OK)
		return 12;
	UINT64 taken = 0, last = 0;
	const DWORD start = GetTickCount();
	while (GetTickCount() - start < 300) {
		if (WaitForSingleObject(ready, 2000) != WAIT_OBJECT_0)
			return 13;
		while (IAudioCaptureClient_GetNextPacketSize(capture, &packet) == S_OK && packet) {
			if (IAudioCaptureClient_GetBuffer(capture, &data, &frames, &flags, &position, &counter) != S_OK || frames != packet || !data)
				return 14;
			BYTE *again;
			UINT32 more;
			if (IAudioCaptureClient_GetBuffer(capture, &again, &more, &flags, NULL, NULL) != AUDCLNT_E_OUT_OF_ORDER)
				return 15;
			if (IAudioCaptureClient_ReleaseBuffer(capture, frames + 1) != AUDCLNT_E_INVALID_SIZE)
				return 16;
			if (position < last || IAudioCaptureClient_ReleaseBuffer(capture, frames) != S_OK)
				return 17;
			last = position + frames;
			taken += frames;
		}
	}
	/* About 300 ms of sound at the mix rate, give or take the packets still in flight. */
	if (taken < format->nSamplesPerSec / 10 || taken > format->nSamplesPerSec / 2)
		return 18;
	if (IAudioClient_Stop(client) != S_OK || IAudioClient_Reset(client) != S_OK)
		return 19;
	IAudioCaptureClient_Release(capture);
	return IAudioClient_Release(client) ? 20 : 0;
}
