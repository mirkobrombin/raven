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
	/* The first buffer is written before the start. */
	if (IAudioRenderClient_GetBuffer(render, FRAMES, &data) != S_OK ||
		IAudioRenderClient_ReleaseBuffer(render, FRAMES, AUDCLNT_BUFFERFLAGS_SILENT) != S_OK || IAudioClient_Start(client) != S_OK)
		return 18;
	const DWORD before = GetTickCount();
	UINT64 last = 0, position = 0, frequency = 0;
	for (int period = 0; period < PERIODS; ++period) {
		if (WaitForSingleObject(event, 2000) != WAIT_OBJECT_0)
			return 19;
		if (IAudioRenderClient_GetBuffer(render, FRAMES, &data) != S_OK)
			return 20;
		if (IAudioRenderClient_ReleaseBuffer(render, FRAMES, AUDCLNT_BUFFERFLAGS_SILENT) != S_OK)
			return 21;
		if (IAudioClock_GetPosition(clock, &position, NULL) != S_OK || position < last)
			return 22;
		last = position;
	}
	/* The events pace the program: half a second for fifty, never less; a busy machine may take longer. */
	if (GetTickCount() - before < (PERIODS - 3) * 10)
		return 23;
	/* The clock stands inside what was written, and no more than a few buffers behind it. */
	if (IAudioClock_GetFrequency(clock, &frequency) != S_OK || frequency != 48000 * 4 || last > (UINT64)(PERIODS + 1) * FRAMES * 4 ||
		last < (UINT64)(PERIODS - 3) * FRAMES * 4)
		return 24;
	if (IAudioClient_Stop(client) != S_OK || IAudioClient_Reset(client) != S_OK)
		return 25;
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

static int check_both(void)
{
	IAudioClient *speaker = open_client(eRender), *microphone = open_client(eCapture);
	IAudioRenderClient *render = NULL;
	IAudioCaptureClient *capture = NULL;
	HANDLE played = CreateEventW(NULL, FALSE, FALSE, NULL), recorded = CreateEventW(NULL, FALSE, FALSE, NULL);
	if (!speaker || !microphone || start_exclusive(speaker, PERIOD, PERIOD) != S_OK || start_exclusive(microphone, PERIOD, PERIOD) != S_OK)
		return 30;
	if (IAudioClient_SetEventHandle(speaker, played) != S_OK || IAudioClient_SetEventHandle(microphone, recorded) != S_OK ||
		IAudioClient_GetService(speaker, &IID_IAudioRenderClient, (void **)&render) != S_OK ||
		IAudioClient_GetService(microphone, &IID_IAudioCaptureClient, (void **)&capture) != S_OK)
		return 31;
	BYTE *data;
	if (IAudioRenderClient_GetBuffer(render, FRAMES, &data) != S_OK ||
		IAudioRenderClient_ReleaseBuffer(render, FRAMES, AUDCLNT_BUFFERFLAGS_SILENT) != S_OK ||
		IAudioClient_Start(microphone) != S_OK || IAudioClient_Start(speaker) != S_OK)
		return 32;
	if (WaitForSingleObject(recorded, 2000) != WAIT_OBJECT_0)
		return 33;
	UINT64 next = 0, position;
	UINT32 empty = 0;
	for (int period = 0; period < PERIODS; ++period) {
		if (WaitForSingleObject(played, 2000) != WAIT_OBJECT_0)
			return 34;
		UINT32 frames = 0;
		DWORD flags;
		const HRESULT result = IAudioCaptureClient_GetBuffer(capture, &data, &frames, &flags, &position, NULL);
		if (result == AUDCLNT_S_BUFFER_EMPTY)
			++empty;
		else if (result != S_OK || frames != FRAMES || position != next || IAudioCaptureClient_ReleaseBuffer(capture, frames) != S_OK)
			return 35;
		next += frames;
		if (IAudioRenderClient_GetBuffer(render, FRAMES, &data) != S_OK ||
			IAudioRenderClient_ReleaseBuffer(render, FRAMES, AUDCLNT_BUFFERFLAGS_SILENT) != S_OK)
			return 36;
	}
	/* Both follow one clock: a late thread of a busy machine is allowed for, a microphone that drifts is not. */
	if (empty > PERIODS / 10)
		return 37;
	IAudioClient_Stop(speaker);
	IAudioClient_Stop(microphone);
	return 0;
}

int raven_entry(void)
{
	if (FAILED(CoInitializeEx(NULL, COINIT_MULTITHREADED)) ||
		FAILED(CoCreateInstance(&CLSID_MMDeviceEnumerator, NULL, CLSCTX_ALL, &IID_IMMDeviceEnumerator, (void **)&enumerator)))
		return 1;
	const int failed = check_output();
	return failed ? failed : check_both();
}
