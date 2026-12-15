#define INITGUID
#define CINTERFACE
#define COBJMACROS
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <mmreg.h>
#include <mmdeviceapi.h>
#include <audioclient.h>
#include <audiopolicy.h>
#include <endpointvolume.h>

/* What mmdevapi.dll answers to calls out of order and to arguments out of range: the result codes a program tells the cases apart
   by, and no read past a format or count of frames that wrapped. Nothing here needs sound to come out. */
static const WAVEFORMATEX stereo = {WAVE_FORMAT_IEEE_FLOAT, 2, 48000, 48000 * 8, 8, 32, 0};

static IAudioClient *activate(IMMDevice *device)
{
	IAudioClient *client = NULL;
	IMMDevice_Activate(device, &IID_IAudioClient, CLSCTX_ALL, NULL, (void **)&client);
	return client;
}

/* ---- ActivateAudioInterfaceAsync ---- */
/* The tests link no C library: GUIDs are compared here. */
static BOOL same_iid(REFIID left, REFIID right)
{
	const BYTE *a = (const BYTE *)left, *b = (const BYTE *)right;
	for (size_t index = 0; index < sizeof(GUID); ++index)
		if (a[index] != b[index])
			return FALSE;
	return TRUE;
}

#ifndef E_ILLEGAL_METHOD_CALL
#define E_ILLEGAL_METHOD_CALL ((HRESULT)0x8000000EL)
#endif
#ifndef E_NOT_FOUND
#define E_NOT_FOUND ((HRESULT)0x80070490L)
#endif
typedef HRESULT (WINAPI *activate_async)(LPCWSTR, REFIID, PROPVARIANT *, IActivateAudioInterfaceCompletionHandler *,
	IActivateAudioInterfaceAsyncOperation **);

/* A handler that is neither agile nor kept by reference, as a plain one may be on Windows 10: it is called all the same. */
struct completion {
	IActivateAudioInterfaceCompletionHandler iface;
	DWORD thread;
	HRESULT result;
	IUnknown *activated;
};

static HANDLE completed_event;

static HRESULT WINAPI completion_query(IActivateAudioInterfaceCompletionHandler *iface, REFIID iid, void **out)
{
	if (!out)
		return E_POINTER;
	*out = NULL;
	if (!same_iid(iid, &IID_IUnknown) && !same_iid(iid, &IID_IActivateAudioInterfaceCompletionHandler))
		return E_NOINTERFACE;
	*out = iface;
	return S_OK;
}

static ULONG WINAPI completion_reference(IActivateAudioInterfaceCompletionHandler *iface) { return 1; }

static HRESULT WINAPI completion_done(IActivateAudioInterfaceCompletionHandler *iface, IActivateAudioInterfaceAsyncOperation *operation)
{
	struct completion *self = (struct completion *)iface;
	self->thread = GetCurrentThreadId();
	const HRESULT result = IActivateAudioInterfaceAsyncOperation_GetActivateResult(operation, &self->result, &self->activated);
	SetEvent(completed_event);
	return result;
}

static IActivateAudioInterfaceCompletionHandlerVtbl completion_table = {completion_query, completion_reference, completion_reference,
	completion_done};
static struct completion handler = {{&completion_table}, 0, E_PENDING, NULL};

/* Activates the audio client of the endpoint a path names: the result is not known before the handler is called, and the handler is
 * called on another thread with the result a program expects for that path. */
static void diag(const char *tag, DWORD a, DWORD b)
{
	char line[96], *digits = line;
	for (const char *letter = tag; *letter; ++letter)
		*digits++ = *letter;
	*digits++ = ' ';
	*digits++ = 'a';
	*digits++ = '=';
	for (int shift = 28; shift >= 0; shift -= 4)
		*digits++ = "0123456789abcdef"[(a >> shift) & 0xf];
	*digits++ = ' ';
	*digits++ = 'b';
	*digits++ = '=';
	for (int shift = 28; shift >= 0; shift -= 4)
		*digits++ = "0123456789abcdef"[(b >> shift) & 0xf];
	*digits++ = '\n';
	DWORD written;
	WriteFile(GetStdHandle(STD_OUTPUT_HANDLE), line, (DWORD)(digits - line), &written, NULL);
}

static int activate_by(activate_async activate, LPCWSTR path, HRESULT expected, PROPVARIANT *parameters)
{
	IActivateAudioInterfaceAsyncOperation *operation = NULL;
	const HRESULT started = activate(path, &IID_IAudioClient, parameters, &handler.iface, &operation);
	if (started != S_OK || !operation) {
		diag("DIAG1", (DWORD)started, operation ? 1 : 0);
		return 1;
	}
	HRESULT early = S_OK;
	IUnknown *early_interface = NULL;
	const HRESULT before = IActivateAudioInterfaceAsyncOperation_GetActivateResult(operation, &early, &early_interface);
	const DWORD waited = WaitForSingleObject(completed_event, 10000);
	ResetEvent(completed_event);
	IActivateAudioInterfaceAsyncOperation_Release(operation);
	if (waited != WAIT_OBJECT_0) {
		diag("DIAG2", waited, 0);
		return 2;
	}
	if (before != E_ILLEGAL_METHOD_CALL || early_interface) {
		diag("DIAG3", (DWORD)before, early_interface ? 1 : 0);
		return 3;
	}
	if (handler.result != expected || handler.thread != GetCurrentThreadId()) {
		diag("DIAG4", (DWORD)handler.result, handler.thread);
		return 4;
	}
	if (expected != S_OK) {
		if (handler.activated)
			diag("DIAG5", 0, 0);
		return handler.activated ? 5 : 0;
	}
	IAudioClient *client = NULL;
	const HRESULT queried = handler.activated ? IUnknown_QueryInterface(handler.activated, &IID_IAudioClient, (void **)&client) : E_POINTER;
	if (handler.activated)
		IUnknown_Release(handler.activated);
	handler.activated = NULL;
	if (queried != S_OK) {
		diag("DIAG6", (DWORD)queried, 0);
		return 6;
	}
	IAudioClient_Release(client);
	return 0;
}

int raven_entry(void)
{
	IMMDeviceEnumerator *enumerator = NULL;
	IMMDevice *device = NULL, *other = NULL;
	IMMDeviceCollection *list = NULL;
	if (FAILED(CoInitializeEx(NULL, COINIT_MULTITHREADED)))
		return 1;
	if (FAILED(CoCreateInstance(&CLSID_MMDeviceEnumerator, NULL, CLSCTX_ALL, &IID_IMMDeviceEnumerator, (void **)&enumerator)))
		return 2;
	if (FAILED(IMMDeviceEnumerator_GetDefaultAudioEndpoint(enumerator, eRender, eConsole, &device)))
		return 3;
	/* A role or a state that does not exist. */
	if (IMMDeviceEnumerator_GetDefaultAudioEndpoint(enumerator, eRender, (ERole)99, &other) != E_INVALIDARG)
		return 4;
	if (IMMDeviceEnumerator_EnumAudioEndpoints(enumerator, eRender, 0x100, &list) != E_INVALIDARG)
		return 5;

	/* A duration whose count of frames does not fit is refused, not cut to a buffer of a frame or none. */
	static const REFERENCE_TIME wrapping[] = {0x7fffffffffffffffll, 894784853334ll, 894784853400ll, -1};
	for (int index = 0; index < 4; ++index) {
		IAudioClient *client = activate(device);
		UINT32 frames = 0;
		if (!client)
			return 6;
		if (SUCCEEDED(IAudioClient_Initialize(client, AUDCLNT_SHAREMODE_SHARED, 0, wrapping[index], 0, &stereo, NULL)) &&
			(FAILED(IAudioClient_GetBufferSize(client, &frames)) || frames < 480))
			return 10 + index;
		IAudioClient_Release(client);
	}

	/* A format at the end of mapped memory whose cbSize is wild: only the format itself is read. */
	BYTE *pages = VirtualAlloc(NULL, 8192, MEM_RESERVE, PAGE_NOACCESS);
	if (!pages || !VirtualAlloc(pages, 4096, MEM_COMMIT, PAGE_READWRITE))
		return 20;
	WAVEFORMATEX *wild = (WAVEFORMATEX *)(pages + 4096 - sizeof(WAVEFORMATEX));
	*wild = stereo;
	wild->cbSize = 0xffff;
	IAudioClient *client = activate(device);
	if (!client || FAILED(IAudioClient_Initialize(client, AUDCLNT_SHAREMODE_SHARED, 0, 0, 0, wild, NULL)))
		return 21;

	/* The services of a stream that plays. */
	IAudioRenderClient *render = NULL;
	void *capture = NULL;
	if (IAudioClient_GetService(client, &IID_IAudioCaptureClient, &capture) != AUDCLNT_E_WRONG_ENDPOINT_TYPE)
		return 30;
	if (FAILED(IAudioClient_GetService(client, &IID_IAudioRenderClient, (void **)&render)))
		return 31;

	/* A buffer released that was never taken, and one released larger than it was taken, which the program still holds. */
	BYTE *data = NULL;
	if (IAudioRenderClient_ReleaseBuffer(render, 1, 0) != AUDCLNT_E_OUT_OF_ORDER)
		return 40;
	if (FAILED(IAudioRenderClient_GetBuffer(render, 100, &data)))
		return 41;
	if (IAudioRenderClient_ReleaseBuffer(render, 101, 0) != AUDCLNT_E_INVALID_SIZE)
		return 42;
	if (IAudioRenderClient_ReleaseBuffer(render, 100, AUDCLNT_BUFFERFLAGS_SILENT) != S_OK)
		return 43;

	/* Started twice, reset while it runs, and reset while the program holds a buffer. */
	if (FAILED(IAudioClient_Start(client)))
		return 50;
	if (IAudioClient_Start(client) != AUDCLNT_E_NOT_STOPPED)
		return 51;
	if (IAudioClient_Reset(client) != AUDCLNT_E_NOT_STOPPED)
		return 52;
	if (FAILED(IAudioClient_Stop(client)))
		return 53;
	if (FAILED(IAudioRenderClient_GetBuffer(render, 1, &data)))
		return 54;
	if (IAudioClient_Reset(client) != AUDCLNT_E_BUFFER_OPERATION_PENDING)
		return 55;
	if (FAILED(IAudioRenderClient_ReleaseBuffer(render, 0, 0)) || FAILED(IAudioClient_Reset(client)))
		return 56;

	/* A volume that is not a number is no volume. */
	ISimpleAudioVolume *simple = NULL;
	IAudioStreamVolume *levels = NULL;
	IAudioEndpointVolume *endpoint = NULL;
	const union { UINT32 bits; float value; } nan = {0x7fc00000};
	if (FAILED(IAudioClient_GetService(client, &IID_ISimpleAudioVolume, (void **)&simple)) ||
		FAILED(IAudioClient_GetService(client, &IID_IAudioStreamVolume, (void **)&levels)) ||
		FAILED(IMMDevice_Activate(device, &IID_IAudioEndpointVolume, CLSCTX_ALL, NULL, (void **)&endpoint)))
		return 60;
	if (ISimpleAudioVolume_SetMasterVolume(simple, nan.value, NULL) != E_INVALIDARG)
		return 61;
	if (IAudioStreamVolume_SetChannelVolume(levels, 0, nan.value) != E_INVALIDARG)
		return 62;
	float pair[2] = {1.0f, nan.value};
	if (IAudioStreamVolume_SetAllVolumes(levels, 2, pair) != E_INVALIDARG)
		return 63;
	if (IAudioEndpointVolume_SetMasterVolumeLevelScalar(endpoint, nan.value, NULL) != E_INVALIDARG)
		return 64;
	if (IAudioEndpointVolume_SetMasterVolumeLevel(endpoint, nan.value, NULL) != E_INVALIDARG)
		return 65;
	float level = 0.0f;
	if (FAILED(ISimpleAudioVolume_GetMasterVolume(simple, &level)) || level != 1.0f)
		return 66;
	IAudioClient_Release(client);

	/* A shared stream of a period the engine does not have. */
	IAudioClient3 *shared = NULL;
	if (FAILED(IMMDevice_Activate(device, &IID_IAudioClient3, CLSCTX_ALL, NULL, (void **)&shared)))
		return 70;
	if (IAudioClient3_InitializeSharedAudioStream(shared, 0, 7, &stereo, NULL) != AUDCLNT_E_INVALID_DEVICE_PERIOD)
		return 71;
	if (FAILED(IAudioClient3_InitializeSharedAudioStream(shared, 0, 480, &stereo, NULL)))
		return 72;
	IAudioClient3_Release(shared);

	/* A single block leaves room in the buffer as it plays, not only once it has played. */
	IAudioClient *playing = activate(device);
	IAudioRenderClient *writer = NULL;
	IAudioClock *clock = NULL;
	UINT32 frames = 0, before = 0, after = 0;
	UINT64 rate = 0, heard = 0;
	if (!playing || FAILED(IAudioClient_Initialize(playing, AUDCLNT_SHAREMODE_SHARED, 0, 10000000, 0, &stereo, NULL)) ||
		FAILED(IAudioClient_GetService(playing, &IID_IAudioRenderClient, (void **)&writer)) || FAILED(IAudioClient_GetBufferSize(playing, &frames)) ||
		FAILED(IAudioClient_GetService(playing, &IID_IAudioClock, (void **)&clock)) || FAILED(IAudioClock_GetFrequency(clock, &rate)))
		return 80;
	if (FAILED(IAudioRenderClient_GetBuffer(writer, frames, &data)) || FAILED(IAudioRenderClient_ReleaseBuffer(writer, frames, AUDCLNT_BUFFERFLAGS_SILENT)) ||
		FAILED(IAudioClient_GetCurrentPadding(playing, &before)) || FAILED(IAudioClient_Start(playing)))
		return 81;
	/* Up to 2 s for the speaker to play a period, 10 ms by the clock. */
	for (int wait = 0; wait < 200 && SUCCEEDED(IAudioClock_GetPosition(clock, &heard, NULL)) && heard < rate / 100; ++wait)
		Sleep(10);
	/* That period and the engine's read-ahead of three periods left the buffer. */
	if (FAILED(IAudioClient_GetCurrentPadding(playing, &after)) || after > before - 4 * 480)
		return 82;
	IAudioClient_Stop(playing);
	IAudioClock_Release(clock);
	IAudioRenderClient_Release(writer);
	IAudioClient_Release(playing);

	/* A program that keeps a period or two written, as XAudio2 does: nothing is read before the start, and once the stream runs Raven's
	 * engine has read three periods ahead of the speaker (on Windows the first period is read at the next device period), so a full buffer
	 * has room for a period at once; the last frame stays unread until it is heard. */
	IAudioClient *ahead = activate(device);
	UINT32 room = 0, held = 0;
	if (!ahead || FAILED(IAudioClient_Initialize(ahead, AUDCLNT_SHAREMODE_SHARED, 0, 0, 0, &stereo, NULL)) ||
		FAILED(IAudioClient_GetService(ahead, &IID_IAudioRenderClient, (void **)&writer)) || FAILED(IAudioClient_GetBufferSize(ahead, &room)))
		return 83;
	if (FAILED(IAudioRenderClient_GetBuffer(writer, room, &data)) || FAILED(IAudioRenderClient_ReleaseBuffer(writer, room, AUDCLNT_BUFFERFLAGS_SILENT)) ||
		FAILED(IAudioClient_GetCurrentPadding(ahead, &held)) || held != room)
		return 84;
	if (FAILED(IAudioClient_Start(ahead)) || FAILED(IAudioClient_GetCurrentPadding(ahead, &held)) || held > 1 ||
		FAILED(IAudioRenderClient_GetBuffer(writer, room / 2, &data)) || FAILED(IAudioRenderClient_ReleaseBuffer(writer, room / 2, AUDCLNT_BUFFERFLAGS_SILENT)))
		return 85;
	/* A reset forgets what was read: nothing is held, and no more than the buffer can be asked for. */
	if (FAILED(IAudioClient_Stop(ahead)) || FAILED(IAudioClient_Reset(ahead)) || FAILED(IAudioClient_GetCurrentPadding(ahead, &held)) || held ||
		IAudioRenderClient_GetBuffer(writer, room + 1, &data) != AUDCLNT_E_BUFFER_TOO_LARGE)
		return 86;
	/* The padding after a Stop is the same whether or not the program asked for it while the stream ran. */
	if (FAILED(IAudioRenderClient_GetBuffer(writer, room, &data)) || FAILED(IAudioRenderClient_ReleaseBuffer(writer, room, AUDCLNT_BUFFERFLAGS_SILENT)) ||
		FAILED(IAudioClient_Start(ahead)) || FAILED(IAudioClient_Stop(ahead)) || FAILED(IAudioClient_GetCurrentPadding(ahead, &held)) || held > 1)
		return 87;
	IAudioRenderClient_Release(writer);
	IAudioClient_Release(ahead);

	/* The endpoint by its identifier, by the path MediaDevice gives, and by the class of its flow alone; the microphone the same way.
	 * A path that names nothing, and a call with parameters, end with their reasons. */
	activate_async activate = (activate_async)(void *)GetProcAddress(GetModuleHandleW(L"mmdevapi.dll"), "ActivateAudioInterfaceAsync");
	LPWSTR identifier = NULL, input = NULL;
	if (!activate || FAILED(IMMDevice_GetId(device, &identifier)) || FAILED(IMMDeviceEnumerator_GetDefaultAudioEndpoint(enumerator, eCapture, eConsole, &other)) ||
		FAILED(IMMDevice_GetId(other, &input)) || !(completed_event = CreateEventW(NULL, TRUE, FALSE, NULL)))
		return 90;
	static const WCHAR prefix[] = L"\\\\?\\SWD#MMDEVAPI#";
	PROPVARIANT parameters = {0};
	static const WCHAR render_class[] = L"{e6327cad-dcec-4949-ae8a-991e976a79d2}", capture_class[] = L"{2eef81be-33fa-4800-9670-1cd474972c3f}";
	WCHAR path[200], input_path[200];
	lstrcpyW(path, prefix);
	lstrcatW(path, identifier);
	lstrcatW(path, L"#");
	lstrcatW(path, render_class);
	lstrcpyW(input_path, prefix);
	lstrcatW(input_path, input);
	lstrcatW(input_path, L"#");
	lstrcatW(input_path, capture_class);
	int failure = activate_by(activate, identifier, S_OK, NULL) ? 1 : activate_by(activate, path, S_OK, NULL) ? 2 :
		activate_by(activate, render_class, S_OK, NULL) ? 3 : activate_by(activate, input_path, S_OK, NULL) ? 4 :
		activate_by(activate, capture_class, S_OK, NULL) ? 5 : activate_by(activate, L"{0.0.0.00000000}.{no-endpoint}", E_NOT_FOUND, NULL) ? 6 :
		activate_by(activate, identifier, E_INVALIDARG, &parameters) ? 7 : 0;
	IActivateAudioInterfaceAsyncOperation *refused = (IActivateAudioInterfaceAsyncOperation *)1;
	if (!failure && (activate(NULL, &IID_IAudioClient, NULL, &handler.iface, &refused) != E_INVALIDARG || refused ||
		activate(identifier, &IID_IAudioClient, NULL, NULL, &refused) != E_INVALIDARG))
		failure = 8;
	CoTaskMemFree(identifier);
	CoTaskMemFree(input);
	CloseHandle(completed_event);
	IMMDevice_Release(other);
	return failure ? 90 + failure : 0;
}
