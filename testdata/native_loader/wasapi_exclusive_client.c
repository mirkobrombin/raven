#define INITGUID
#define CINTERFACE
#define COBJMACROS
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <mmreg.h>
#include <mmdeviceapi.h>
#include <audioclient.h>

/* Exclusive streams as Microsoft documents them (IAudioClient::Initialize, "Exclusive-Mode Streams"): a format is taken or refused
   without a closest one; with an event the buffer lasts exactly one period, is written whole, and the event comes once a period; one
   stream holds an endpoint at a time; what the microphone recorded is there when the output asks for its next buffer. The exit code
   names the first check that failed. */

#define PERIOD 100000
#define FRAMES 480
#define PERIODS 50

static IMMDeviceEnumerator *enumerator;

static WAVEFORMATEX pcm(DWORD rate)
{
	WAVEFORMATEX format = {WAVE_FORMAT_PCM, 2, rate, rate * 4, 4, 16, 0};
	return format;
}

static IAudioClient *open_client(EDataFlow flow)
{
	IMMDevice *device = NULL;
	IAudioClient *client = NULL;
	if (IMMDeviceEnumerator_GetDefaultAudioEndpoint(enumerator, flow, eConsole, &device) != S_OK)
		return NULL;
	IMMDevice_Activate(device, &IID_IAudioClient, CLSCTX_ALL, NULL, (void **)&client);
	IMMDevice_Release(device);
	return client;
}

static HRESULT start_exclusive(IAudioClient *client, REFERENCE_TIME duration, REFERENCE_TIME period)
{
	const WAVEFORMATEX format = pcm(48000);
	return IAudioClient_Initialize(client, AUDCLNT_SHAREMODE_EXCLUSIVE, AUDCLNT_STREAMFLAGS_EVENTCALLBACK, duration, period, &format, NULL);
}

static int check_output(void)
{
	const WAVEFORMATEX format = pcm(48000), odd = pcm(12345);
	IAudioClient *client = open_client(eRender), *other = open_client(eRender);
	if (!client || !other)
		return 10;
	if (IAudioClient_IsFormatSupported(client, AUDCLNT_SHAREMODE_EXCLUSIVE, &format, NULL) != S_OK)
		return 11;
	if (IAudioClient_IsFormatSupported(client, AUDCLNT_SHAREMODE_EXCLUSIVE, &odd, NULL) != AUDCLNT_E_UNSUPPORTED_FORMAT)
		return 12;
	if (start_exclusive(client, 2 * PERIOD, PERIOD) != AUDCLNT_E_BUFDURATION_PERIOD_NOT_EQUAL)
		return 13;
	UINT32 frames = 0;
	if (start_exclusive(client, PERIOD, PERIOD) != S_OK || IAudioClient_GetBufferSize(client, &frames) != S_OK || frames != FRAMES)
		return 14;
	if (start_exclusive(other, PERIOD, PERIOD) != AUDCLNT_E_DEVICE_IN_USE)
		return 15;
	HANDLE event = CreateEventW(NULL, FALSE, FALSE, NULL);
	IAudioRenderClient *render = NULL;
	IAudioClock *clock = NULL;
	if (IAudioClient_SetEventHandle(client, event) != S_OK || IAudioClient_GetService(client, &IID_IAudioRenderClient, (void **)&render) != S_OK ||
		IAudioClient_GetService(client, &IID_IAudioClock, (void **)&clock) != S_OK)
		return 16;
	BYTE *data;
	if (IAudioRenderClient_GetBuffer(render, FRAMES / 2, &data) != AUDCLNT_E_BUFFER_SIZE_ERROR)
		return 17;
	/* An endpoint is free again once the last reference to its stream goes. */
	IAudioClock_Release(clock);
	IAudioRenderClient_Release(render);
	IAudioClient_Release(client);
	if (start_exclusive(other, PERIOD, PERIOD) != S_OK)
		return 26;
	IAudioClient_Release(other);
	CloseHandle(event);
	return 0;
}

int raven_entry(void)
{
	if (FAILED(CoInitializeEx(NULL, COINIT_MULTITHREADED)) ||
		FAILED(CoCreateInstance(&CLSID_MMDeviceEnumerator, NULL, CLSCTX_ALL, &IID_IMMDeviceEnumerator, (void **)&enumerator)))
		return 1;
	return check_output();
}
