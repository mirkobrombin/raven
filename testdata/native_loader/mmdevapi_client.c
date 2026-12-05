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

#ifndef E_ILLEGAL_METHOD_CALL
#define E_ILLEGAL_METHOD_CALL ((HRESULT)0x8000000EL)
#endif

/* What mmdevapi.dll answers to calls out of order and to arguments out of range: the result codes a program tells the cases apart
   by, and no read past a format or count of frames that wrapped. Nothing here needs sound to come out. */
static const WAVEFORMATEX stereo = {WAVE_FORMAT_IEEE_FLOAT, 2, 48000, 48000 * 8, 8, 32, 0};

static IAudioClient *activate(IMMDevice *device)
{
	IAudioClient *client = NULL;
	IMMDevice_Activate(device, &IID_IAudioClient, CLSCTX_ALL, NULL, (void **)&client);
	return client;
}

/* A completion handler of ActivateAudioInterfaceAsync: it notes the thread and apartment it is called on and the operation's result. */
struct handler {
	IActivateAudioInterfaceCompletionHandler iface;
	LONG references;
	HANDLE done;
	DWORD thread;
	APTTYPE apartment;
	HRESULT result;
	IUnknown *activated;
	BOOL agile;
	IUnknown *marshaler;
};

static BOOL same_iid(REFIID left, REFIID right)
{
	const BYTE *a = (const BYTE *)left, *b = (const BYTE *)right;
	for (int at = 0; at < 16; ++at)
		if (a[at] != b[at])
			return FALSE;
	return TRUE;
}

static HRESULT WINAPI handler_query(IActivateAudioInterfaceCompletionHandler *iface, REFIID iid, void **out)
{
	struct handler *self = (struct handler *)iface;
	if (self->marshaler && same_iid(iid, &IID_IMarshal))
		return IUnknown_QueryInterface(self->marshaler, iid, out);
	if (!same_iid(iid, &IID_IUnknown) && !same_iid(iid, &IID_IActivateAudioInterfaceCompletionHandler) &&
		!(self->agile && same_iid(iid, &IID_IAgileObject))) {
		*out = NULL;
		return E_NOINTERFACE;
	}
	*out = iface;
	InterlockedIncrement(&((struct handler *)iface)->references);
	return S_OK;
}

static ULONG WINAPI handler_reference(IActivateAudioInterfaceCompletionHandler *iface)
{
	return InterlockedIncrement(&((struct handler *)iface)->references);
}

static ULONG WINAPI handler_release(IActivateAudioInterfaceCompletionHandler *iface)
{
	return InterlockedDecrement(&((struct handler *)iface)->references);
}

static HRESULT WINAPI handler_completed(IActivateAudioInterfaceCompletionHandler *iface, IActivateAudioInterfaceAsyncOperation *operation)
{
	struct handler *self = (struct handler *)iface;
	APTTYPEQUALIFIER qualifier;
	self->thread = GetCurrentThreadId();
	if (FAILED(CoGetApartmentType(&self->apartment, &qualifier)))
		self->apartment = (APTTYPE)-2;
	if (FAILED(IActivateAudioInterfaceAsyncOperation_GetActivateResult(operation, &self->result, &self->activated)))
		self->result = E_UNEXPECTED;
	SetEvent(self->done);
	return S_OK;
}

static IActivateAudioInterfaceCompletionHandlerVtbl handler_table = {handler_query, handler_reference, handler_release, handler_completed};

typedef HRESULT (WINAPI *activate_async)(LPCWSTR, REFIID, PROPVARIANT *, IActivateAudioInterfaceCompletionHandler *,
	IActivateAudioInterfaceAsyncOperation **);

/* Check the HRESULT returned to the handler, separately from the one that starts the operation. */
static int activate_through(activate_async activate, const WCHAR *path, REFIID iid, HRESULT expected, BOOL capture, BOOL use_marshaler)
{
	struct handler handler = {.iface = {&handler_table}, .references = 1, .agile = !use_marshaler};
	IActivateAudioInterfaceAsyncOperation *operation = NULL;
	if (use_marshaler && CoCreateFreeThreadedMarshaler((IUnknown *)&handler.iface, &handler.marshaler) != S_OK)
		return 1;
	handler.done = CreateEventW(NULL, TRUE, FALSE, NULL);
	if (!handler.done || activate(path, iid, NULL, &handler.iface, &operation) != S_OK || !operation)
		return 1;
	if (WaitForSingleObject(handler.done, 10000) != WAIT_OBJECT_0)
		ExitProcess(92);
	int failure = 0;
	IUnknown *queried = NULL;
	if (handler.thread == GetCurrentThreadId() || handler.apartment != APTTYPE_MTA)
		failure = 2;
	else if (handler.result != expected || (SUCCEEDED(expected) != !!handler.activated))
		failure = 3;
	else if (handler.activated && (IUnknown_QueryInterface(handler.activated, iid, (void **)&queried) != S_OK || !queried))
		failure = 4;
	else if (capture) {
		IAudioClient *client = (IAudioClient *)queried;
		IAudioCaptureClient *input = NULL;
		if (IAudioClient_Initialize(client, AUDCLNT_SHAREMODE_SHARED, 0, 0, 0, &stereo, NULL) != S_OK ||
			IAudioClient_GetService(client, &IID_IAudioCaptureClient, (void **)&input) != S_OK || !input)
			failure = 6;
		if (input)
			IAudioCaptureClient_Release(input);
	}
	if (queried)
		IUnknown_Release(queried);
	if (handler.activated)
		IUnknown_Release(handler.activated);
	/* Wait for the worker to drop its operation reference. The operation must still own the handler. */
	for (int wait = 0; ; ++wait) {
		IActivateAudioInterfaceAsyncOperation_AddRef(operation);
		if (IActivateAudioInterfaceAsyncOperation_Release(operation) == 1)
			break;
		if (wait == 100)
			ExitProcess(97);
		Sleep(10);
	}
	const LONG retained = InterlockedCompareExchange(&handler.references, 0, 0);
	IActivateAudioInterfaceAsyncOperation_Release(operation);
	if (handler.marshaler)
		IUnknown_Release(handler.marshaler);
	CloseHandle(handler.done);
	return retained == 2 && handler.references == 1 ? failure : 5;
}

static const WCHAR render_class[] = L"{e6327cad-dcec-4949-ae8a-991e976a79d2}";
static const WCHAR capture_class[] = L"{2eef81be-33fa-4800-9670-1cd474972c3f}";

/* Each endpoint can be activated by its default interface class, its endpoint ID, or the device interface MediaDevice returns. */
static int activate_endpoint(activate_async activate, IMMDevice *device, BOOL capture)
{
	const WCHAR *interface_class = capture ? capture_class : render_class;
	if (activate_through(activate, interface_class, &IID_IAudioClient, S_OK, capture, FALSE))
		return 1;
	LPWSTR id = NULL;
	WCHAR path[160];
	lstrcpyW(path, L"\\\\?\\SWD#MMDEVAPI#");
	if (FAILED(IMMDevice_GetId(device, &id)) || !id)
		return 2;
	const int raw_failure = activate_through(activate, id, &IID_IAudioClient, S_OK, capture, FALSE);
	if (raw_failure || lstrlenW(path) + lstrlenW(id) + 1 + lstrlenW(interface_class) >= (int)ARRAYSIZE(path)) {
		CoTaskMemFree(id);
		return raw_failure ? 3 : 4;
	}
	lstrcatW(path, id);
	CoTaskMemFree(id);
	lstrcatW(path, L"#");
	WCHAR *suffix = path + lstrlenW(path);
	lstrcpyW(suffix, interface_class);
	if (activate_through(activate, path, &IID_IAudioClient, S_OK, capture, FALSE))
		return 5;
	lstrcpyW(suffix, capture ? render_class : capture_class);
	if (activate_through(activate, path, &IID_IAudioClient, HRESULT_FROM_WIN32(ERROR_NOT_FOUND), FALSE, FALSE))
		return 6;
	return 0;
}

/* A separate STA owns its own enumerator and capture endpoint. No MTA interfaces cross into it. */
static DWORD WINAPI capture_activation(void *parameter)
{
	activate_async activate = (activate_async)parameter;
	if (FAILED(CoInitializeEx(NULL, COINIT_APARTMENTTHREADED)))
		return 98;
	struct handler handler = {.iface = {&handler_table}, .references = 1};
	IActivateAudioInterfaceAsyncOperation *operation = (void *)1;
	IMMDeviceEnumerator *enumerator = NULL;
	IMMDevice *microphone = NULL;
	DWORD failure = 0;
	if (activate(capture_class, &IID_IAudioClient, NULL, &handler.iface, &operation) != E_ILLEGAL_METHOD_CALL || operation)
		failure = 99;
	else if (FAILED(CoCreateInstance(&CLSID_MMDeviceEnumerator, NULL, CLSCTX_ALL, &IID_IMMDeviceEnumerator, (void **)&enumerator)) ||
		IMMDeviceEnumerator_GetDefaultAudioEndpoint(enumerator, eCapture, eConsole, &microphone) != S_OK || !microphone)
		failure = 109;
	else {
		const int input_failure = activate_endpoint(activate, microphone, TRUE);
		if (input_failure)
			failure = 110 + input_failure;
	}
	if (microphone)
		IMMDevice_Release(microphone);
	if (enumerator)
		IMMDeviceEnumerator_Release(enumerator);
	CoUninitialize();
	return failure;
}

/* ActivateAudioInterfaceAsync, by name and ordinal 17. The microphone's IAudioClient exposes IAudioCaptureClient. */
static int activation(IMMDevice *speaker)
{
	HMODULE library = GetModuleHandleW(L"mmdevapi.dll");
	activate_async activate = library ? (activate_async)(void *)GetProcAddress(library, "ActivateAudioInterfaceAsync") : NULL;
	IActivateAudioInterfaceAsyncOperation *operation = (void *)1;
	struct handler handler = {.iface = {&handler_table}, .references = 1, .agile = TRUE};
	if (!activate || (activate_async)(void *)GetProcAddress(library, (LPCSTR)17) != activate)
		return 90;
	const int output_failure = activate_endpoint(activate, speaker, FALSE);
	if (output_failure)
		return 100 + output_failure;
	if (activate_through(activate, render_class, &IID_IAudioEndpointVolume, S_OK, FALSE, TRUE))
		return 91;
	if (activate_through(activate, render_class, &IID_IAudioClock, E_NOINTERFACE, FALSE, FALSE))
		return 93;
	if (activate(render_class, &IID_IAudioClient, NULL, &handler.iface, NULL) != E_POINTER)
		return 94;
	if (activate(render_class, &IID_IAudioClient, NULL, NULL, &operation) != E_INVALIDARG || operation)
		return 95;
	operation = (void *)1;
	if (activate(capture_class, &IID_IAudioClient, NULL, &handler.iface, &operation) != E_ILLEGAL_METHOD_CALL || operation)
		return 96;
	HANDLE thread = CreateThread(NULL, 0, capture_activation, (void *)activate, 0, NULL);
	DWORD status = 98;
	if (thread) {
		if (WaitForSingleObject(thread, 15000) == WAIT_OBJECT_0)
			GetExitCodeThread(thread, &status);
		CloseHandle(thread);
	}
	return (int)status;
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
	UINT32 frames = 0, before = 0, after = 0;
	if (!playing || FAILED(IAudioClient_Initialize(playing, AUDCLNT_SHAREMODE_SHARED, 0, 10000000, 0, &stereo, NULL)) ||
		FAILED(IAudioClient_GetService(playing, &IID_IAudioRenderClient, (void **)&writer)) || FAILED(IAudioClient_GetBufferSize(playing, &frames)))
		return 80;
	if (FAILED(IAudioRenderClient_GetBuffer(writer, frames, &data)) || FAILED(IAudioRenderClient_ReleaseBuffer(writer, frames, AUDCLNT_BUFFERFLAGS_SILENT)) ||
		FAILED(IAudioClient_GetCurrentPadding(playing, &before)) || FAILED(IAudioClient_Start(playing)))
		return 81;
	Sleep(200);
	if (FAILED(IAudioClient_GetCurrentPadding(playing, &after)) || !after || after >= before)
		return 82;
	IAudioClient_Stop(playing);
	IAudioRenderClient_Release(writer);
	IAudioClient_Release(playing);
	const int failure = activation(device);
	IMMDevice_Release(device);
	IMMDeviceEnumerator_Release(enumerator);
	CoUninitialize();
	return failure;
}
