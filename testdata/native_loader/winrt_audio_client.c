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
	if (!IsEqualIID(iid, &IID_IUnknown) && !IsEqualIID(iid, &IID_IActivateAudioInterfaceCompletionHandler))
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
