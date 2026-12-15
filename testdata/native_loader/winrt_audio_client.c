#define INITGUID
#define CINTERFACE
#define COBJMACROS
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <mmdeviceapi.h>
#include <audioclient.h>
#include <roapi.h>
#include <winstring.h>
#include <windows.media.devices.h>

/* A Windows Runtime program reaching its sound: MediaDevice names the default endpoints, and ActivateAudioInterfaceAsync opens them
   by those names. The handler is neither agile nor kept by reference, and the program is in the multithreaded apartment. */
typedef __x_ABI_CWindows_CMedia_CDevices_CIMediaDeviceStatics media_device_statics;
typedef HRESULT (WINAPI *activate_async)(LPCWSTR, REFIID, PROPVARIANT *, IActivateAudioInterfaceCompletionHandler *,
	IActivateAudioInterfaceAsyncOperation **);

/* The tests link no C library: GUIDs and text are compared here. */
static BOOL same_iid(REFIID left, REFIID right)
{
	const BYTE *a = (const BYTE *)left, *b = (const BYTE *)right;
	for (size_t index = 0; index < sizeof(GUID); ++index)
		if (a[index] != b[index])
			return FALSE;
	return TRUE;
}

static BOOL starts_with(const WCHAR *text, const WCHAR *prefix)
{
	for (; *prefix; ++text, ++prefix)
		if (*text != *prefix)
			return FALSE;
	return TRUE;
}

static BOOL holds(const WCHAR *text, const WCHAR *part)
{
	for (; *text; ++text)
		if (starts_with(text, part))
			return TRUE;
	return FALSE;
}

struct completion {
	IActivateAudioInterfaceCompletionHandler iface;
	HANDLE done;
	HRESULT result;
	IUnknown *activated;
};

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
	const HRESULT result = IActivateAudioInterfaceAsyncOperation_GetActivateResult(operation, &self->result, &self->activated);
	SetEvent(self->done);
	return result;
}

static IActivateAudioInterfaceCompletionHandlerVtbl completion_table = {completion_query, completion_reference, completion_reference,
	completion_done};

/* Opens the endpoint a path names and gets the service a flow plays or records with, then lets go of all of it. */
static int open_endpoint(activate_async activate, HSTRING path, REFIID service)
{
	struct completion handler = {{&completion_table}, NULL, E_PENDING, NULL};
	IActivateAudioInterfaceAsyncOperation *operation = NULL;
	IAudioClient *client = NULL;
	int failure = 1;
	if ((handler.done = CreateEventW(NULL, TRUE, FALSE, NULL)) &&
		activate(WindowsGetStringRawBuffer(path, NULL), &IID_IAudioClient, NULL, &handler.iface, &operation) == S_OK && operation) {
		failure = WaitForSingleObject(handler.done, 10000) == WAIT_OBJECT_0 ? 0 : 2;
		IActivateAudioInterfaceAsyncOperation_Release(operation);
		if (!failure && (handler.result != S_OK || !handler.activated))
			failure = 3;
		else if (!failure)
			failure = IUnknown_QueryInterface(handler.activated, &IID_IAudioClient, (void **)&client) == S_OK && client ? 0 : 4;
	}
	WAVEFORMATEX *format = NULL;
	IUnknown *sound = NULL;
	if (!failure && (FAILED(IAudioClient_GetMixFormat(client, &format)) || !format ||
		FAILED(IAudioClient_Initialize(client, AUDCLNT_SHAREMODE_SHARED, 0, 0, 0, format, NULL)) ||
		FAILED(IAudioClient_GetService(client, service, (void **)&sound)) || !sound))
		failure = 5;
	if (sound)
		IUnknown_Release(sound);
	CoTaskMemFree(format);
	if (client)
		IAudioClient_Release(client);
	if (handler.activated)
		IUnknown_Release(handler.activated);
	if (handler.done)
		CloseHandle(handler.done);
	return failure;
}

#ifdef _WIN64
int raven_entry(void)
#else
int _raven_entry(void)
#endif
{
	static const WCHAR class_name[] = L"Windows.Media.Devices.MediaDevice", path_prefix[] = L"\\\\?\\SWD#MMDEVAPI#";
	HSTRING_HEADER header;
	HSTRING name, selector = NULL, output = NULL, input = NULL;
	media_device_statics *devices = NULL;
	if (FAILED(RoInitialize(RO_INIT_MULTITHREADED)) || FAILED(WindowsCreateStringReference(class_name, ARRAYSIZE(class_name) - 1, &header, &name)))
		return 1;
	if (RoGetActivationFactory(name, &IID___x_ABI_CWindows_CMedia_CDevices_CIMediaDeviceStatics, (void **)&devices) != S_OK || !devices)
		return 2;
	/* AudioDeviceRole.Default is 0 and Communications is 1; a role that does not exist is refused. */
	int failure = devices->lpVtbl->GetDefaultAudioRenderId(devices, 0, &output) != S_OK || WindowsIsStringEmpty(output) ? 1 :
		devices->lpVtbl->GetDefaultAudioCaptureId(devices, 1, &input) != S_OK || WindowsIsStringEmpty(input) ? 2 :
		devices->lpVtbl->GetDefaultAudioRenderId(devices, 2, &selector) != E_INVALIDARG || selector ? 3 : 0;
	selector = NULL;
	if (!failure && (devices->lpVtbl->GetAudioRenderSelector(devices, &selector) != S_OK ||
		!holds(WindowsGetStringRawBuffer(selector, NULL), L"System.Devices.InterfaceClassGuid:=\"{e6327cad-dcec-4949-ae8a-991e976a79d2}\"")))
		failure = 4;
	devices->lpVtbl->Release(devices);
	HMODULE library = GetModuleHandleW(L"mmdevapi.dll");
	activate_async activate = library ? (activate_async)(void *)GetProcAddress(library, "ActivateAudioInterfaceAsync") : NULL;
	if (!failure && (!activate || (activate_async)(void *)GetProcAddress(library, (LPCSTR)17) != activate))
		failure = 6;
	if (!failure && (!starts_with(WindowsGetStringRawBuffer(output, NULL), path_prefix) ||
		!starts_with(WindowsGetStringRawBuffer(input, NULL), path_prefix)))
		failure = 7;
	if (!failure)
		failure = open_endpoint(activate, output, &IID_IAudioRenderClient) ? 10 : open_endpoint(activate, input, &IID_IAudioCaptureClient) ? 20 : 0;
	WindowsDeleteString(selector);
	WindowsDeleteString(output);
	WindowsDeleteString(input);
	RoUninitialize();
	return failure;
}
