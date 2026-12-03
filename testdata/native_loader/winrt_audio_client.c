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

#ifndef E_ILLEGAL_METHOD_CALL
#define E_ILLEGAL_METHOD_CALL ((HRESULT)0x8000000EL)
#endif

typedef __x_ABI_CWindows_CMedia_CDevices_CIMediaDeviceStatics media_device_statics;
typedef HRESULT (WINAPI *activate_async)(LPCWSTR, REFIID, PROPVARIANT *, IActivateAudioInterfaceCompletionHandler *,
	IActivateAudioInterfaceAsyncOperation **);

struct completion {
	IActivateAudioInterfaceCompletionHandler iface;
	LONG references;
	HANDLE done;
	HRESULT result;
	IUnknown *activated;
};

static ULONG WINAPI add_ref(IActivateAudioInterfaceCompletionHandler *iface)
{
	return InterlockedIncrement(&((struct completion *)iface)->references);
}

static ULONG WINAPI release(IActivateAudioInterfaceCompletionHandler *iface)
{
	return InterlockedDecrement(&((struct completion *)iface)->references);
}

static BOOL same_iid(REFIID left, REFIID right)
{
	const BYTE *a = (const BYTE *)left, *b = (const BYTE *)right;
	for (size_t index = 0; index < sizeof(GUID); ++index)
		if (a[index] != b[index])
			return FALSE;
	return TRUE;
}

static HRESULT WINAPI query(IActivateAudioInterfaceCompletionHandler *iface, REFIID iid, void **out)
{
	if (!out)
		return E_POINTER;
	*out = NULL;
	if (!same_iid(iid, &IID_IUnknown) && !same_iid(iid, &IID_IAgileObject) &&
		!same_iid(iid, &IID_IActivateAudioInterfaceCompletionHandler))
		return E_NOINTERFACE;
	*out = iface;
	add_ref(iface);
	return S_OK;
}

static HRESULT WINAPI completed(IActivateAudioInterfaceCompletionHandler *iface, IActivateAudioInterfaceAsyncOperation *operation)
{
	struct completion *self = (struct completion *)iface;
	if (FAILED(IActivateAudioInterfaceAsyncOperation_GetActivateResult(operation, &self->result, &self->activated)))
		self->result = E_UNEXPECTED;
	SetEvent(self->done);
	return S_OK;
}

static IActivateAudioInterfaceCompletionHandlerVtbl completion_table = {query, add_ref, release, completed};
/* Each endpoint has its own handler, which also survives a timeout while the worker still owns it. */
static struct completion render = {{&completion_table}, 1}, capture = {{&completion_table}, 1};

/* Open the exact path MediaDevice gives us, without converting it into an MMDevice ID ourselves. */
static int open_endpoint(activate_async activate, HSTRING path, struct completion *completion, REFIID service_iid)
{
	IActivateAudioInterfaceAsyncOperation *operation = NULL;
	completion->done = CreateEventW(NULL, TRUE, FALSE, NULL);
	if (!completion->done)
		return 1;
	if (activate(WindowsGetStringRawBuffer(path, NULL), &IID_IAudioClient, NULL, &completion->iface, &operation) != S_OK || !operation) {
		CloseHandle(completion->done);
		return 2;
	}
	/* CTest runs one guest thread at a time without time slicing. The worker cannot complete until the caller waits. */
	HRESULT early_result = S_OK;
	IUnknown *early_interface = NULL;
	const HRESULT early = IActivateAudioInterfaceAsyncOperation_GetActivateResult(operation, &early_result, &early_interface);
	if (early_interface)
		IUnknown_Release(early_interface);
	const DWORD waited = WaitForSingleObject(completion->done, 10000);
	IActivateAudioInterfaceAsyncOperation_Release(operation);
	if (waited != WAIT_OBJECT_0)
		return 3;
	CloseHandle(completion->done);
	if (completion->result != S_OK || !completion->activated)
		return 4;
	IAudioClient *client = NULL;
	const HRESULT queried = IUnknown_QueryInterface(completion->activated, &IID_IAudioClient, (void **)&client);
	IUnknown_Release(completion->activated);
	if (queried != S_OK || !client)
		return 5;
	if (early != E_ILLEGAL_METHOD_CALL || early_interface) {
		IAudioClient_Release(client);
		return 7;
	}
	WAVEFORMATEX *format = NULL;
	IUnknown *service = NULL;
	const BOOL opened = IAudioClient_GetMixFormat(client, &format) == S_OK && format &&
		IAudioClient_Initialize(client, AUDCLNT_SHAREMODE_SHARED, 0, 0, 0, format, NULL) == S_OK &&
		IAudioClient_GetService(client, service_iid, (void **)&service) == S_OK && service;
	if (service)
		IUnknown_Release(service);
	CoTaskMemFree(format);
	IAudioClient_Release(client);
	return opened ? 0 : 6;
}

int raven_entry(void)
{
	static const WCHAR class_name[] = L"Windows.Media.Devices.MediaDevice";
	HSTRING_HEADER header;
	HSTRING name, output = NULL, input = NULL;
	media_device_statics *devices = NULL;
	const GUID *iid = &IID___x_ABI_CWindows_CMedia_CDevices_CIMediaDeviceStatics;
	if (FAILED(RoInitialize(RO_INIT_SINGLETHREADED)))
		return 1;
	if (FAILED(WindowsCreateStringReference(class_name, ARRAYSIZE(class_name) - 1, &header, &name)) ||
		RoGetActivationFactory(name, iid, (void **)&devices) != S_OK || !devices)
		return 2;
	/* AudioDeviceRole.Default is 0. */
	if (devices->lpVtbl->GetDefaultAudioRenderId(devices, 0, &output) != S_OK || WindowsIsStringEmpty(output) ||
		devices->lpVtbl->GetDefaultAudioCaptureId(devices, 0, &input) != S_OK || WindowsIsStringEmpty(input))
		return 3;
	devices->lpVtbl->Release(devices);
	HMODULE library = GetModuleHandleW(L"mmdevapi.dll");
	activate_async activate = library ? (activate_async)(void *)GetProcAddress(library, (LPCSTR)17) : NULL;
	if (!activate || (activate_async)(void *)GetProcAddress(library, "ActivateAudioInterfaceAsync") != activate)
		return 4;
	const int render_failure = open_endpoint(activate, output, &render, &IID_IAudioRenderClient);
	const int capture_failure = open_endpoint(activate, input, &capture, &IID_IAudioCaptureClient);
	WindowsDeleteString(output);
	WindowsDeleteString(input);
	RoUninitialize();
	return render_failure ? 10 + render_failure : capture_failure ? 20 + capture_failure : 0;
}
