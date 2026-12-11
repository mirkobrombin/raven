/* SPDX-License-Identifier: MIT
 * See LICENSES/MIT.txt.
 */
/* Windows.Media.Devices.MediaDevice: the default audio endpoints of the Windows Runtime, named by the device interface path that
 * ActivateAudioInterfaceAsync takes. The runtime has one endpoint for each flow and that default never changes, so a program that
 * subscribes to a change of it is registered and never called. */
#include "object.h"
#include "../raven-media/endpoint_path.h"
#include <mmdeviceapi.h>

static const IID iid_media_device = {0xaa2d9a40, 0x909f, 0x4bba, {0xbf, 0x8b, 0x0c, 0x0d, 0x29, 0x6f, 0x14, 0xf0}};
static const CLSID class_enumerator = {0xbcde0395, 0xe52f, 0x467c, {0x8e, 0x3d, 0xc4, 0x57, 0x92, 0x91, 0x69, 0x2e}};
static const IID iid_enumerator = {0xa95664d2, 0x9614, 0x4f35, {0xa7, 0x46, 0xde, 0x8d, 0xb6, 0x36, 0x17, 0xe6}};
static const WCHAR camera_interface_class[] = L"{e5323777-f976-4f5b-9b55-b94699c46e44}";

/* An Advanced Query Syntax selector for the enabled devices of an interface class. */
static HRESULT device_selector(const WCHAR *interface_class, HSTRING *out)
{
	if (!out)
		return E_POINTER;
	WCHAR selector[200] = L"System.Devices.InterfaceClassGuid:=\"";
	lstrcatW(selector, interface_class);
	lstrcatW(selector, L"\" AND System.Devices.InterfaceEnabled:=System.StructuredQueryType.Boolean#True");
	return WindowsCreateString(selector, (UINT32)lstrlenW(selector), out);
}

static HRESULT WINAPI capture_selector(void *iface, HSTRING *out) { return device_selector(capture_interface_class, out); }
static HRESULT WINAPI render_selector(void *iface, HSTRING *out) { return device_selector(render_interface_class, out); }
static HRESULT WINAPI video_selector(void *iface, HSTRING *out) { return device_selector(camera_interface_class, out); }

/* The default endpoint of a flow, as AudioDeviceRole chooses it: Default is the console one and Communications the one of calls.
 * An endpoint that is not there gives an empty string, as on Windows. */
static HRESULT default_endpoint(EDataFlow flow, INT32 role, HSTRING *out)
{
	if (!out)
		return E_POINTER;
	*out = NULL;
	if (role != 0 && role != 1)
		return E_INVALIDARG;
	IMMDeviceEnumerator *enumerator = NULL;
	IMMDevice *device = NULL;
	LPWSTR identifier = NULL;
	HRESULT result = CoCreateInstance(&class_enumerator, NULL, CLSCTX_ALL, &iid_enumerator, (void **)&enumerator);
	if (FAILED(result))
		return result;
	result = IMMDeviceEnumerator_GetDefaultAudioEndpoint(enumerator, flow, role ? eCommunications : eConsole, &device);
	IMMDeviceEnumerator_Release(enumerator);
	if (result == NOT_FOUND)
		return S_OK;
	if (SUCCEEDED(result))
		result = IMMDevice_GetId(device, &identifier);
	if (device)
		IMMDevice_Release(device);
	if (SUCCEEDED(result) && identifier) {
		const WCHAR *interface_class = flow_interface_class(flow == eCapture);
		WCHAR *path = ALLOC(endpoint_path_size(identifier, interface_class) * sizeof *path);
		if (!path)
			result = E_OUTOFMEMORY;
		else {
			endpoint_path_write(path, identifier, interface_class);
			result = WindowsCreateString(path, (UINT32)lstrlenW(path), out);
			FREE(path);
		}
	}
	if (identifier)
		CoTaskMemFree(identifier);
	return result;
}

static HRESULT WINAPI default_capture(void *iface, INT32 role, HSTRING *out) { return default_endpoint(eCapture, role, out); }
static HRESULT WINAPI default_render(void *iface, INT32 role, HSTRING *out) { return default_endpoint(eRender, role, out); }

/* The handlers of a change of the default endpoint, under one lock for both lists. */
static SRWLOCK changed_lock = SRWLOCK_INIT;
static struct handlers capture_changed, render_changed;

static HRESULT add_handler(struct handlers *list, void *handler, INT64 *token)
{
	AcquireSRWLockExclusive(&changed_lock);
	const HRESULT result = handlers_add(list, handler, token);
	ReleaseSRWLockExclusive(&changed_lock);
	return result;
}

static HRESULT remove_handler(struct handlers *list, INT64 token)
{
	AcquireSRWLockExclusive(&changed_lock);
	const HRESULT result = handlers_remove(list, token);
	ReleaseSRWLockExclusive(&changed_lock);
	return result;
}

static HRESULT WINAPI add_capture_changed(void *iface, void *handler, INT64 *token) { return add_handler(&capture_changed, handler, token); }
static HRESULT WINAPI remove_capture_changed(void *iface, INT64 token) { return remove_handler(&capture_changed, token); }
static HRESULT WINAPI add_render_changed(void *iface, void *handler, INT64 *token) { return add_handler(&render_changed, handler, token); }
static HRESULT WINAPI remove_render_changed(void *iface, INT64 token) { return remove_handler(&render_changed, token); }

/* IMediaDeviceStatics: the three selectors, the two default endpoints, then a pair to add and remove a handler of each change. */
TABLE(media_device_factory_table, 0, FACTORY);
TABLE(media_device_statics_table, 1, INSPECTABLE, (const void *)capture_selector, (const void *)render_selector,
	(const void *)video_selector, (const void *)default_capture, (const void *)default_render, (const void *)add_capture_changed,
	(const void *)remove_capture_changed, (const void *)add_render_changed, (const void *)remove_render_changed);
static const struct face_iid media_device_iids[] = {{&iid_factory, 0}, {&iid_media_device, 1}, {NULL, 0}};
static const struct kind media_device_kind = {"MediaDevice", L"Windows.Media.Devices.MediaDevice", media_device_iids, NULL};
struct object media_device_class = {{media_device_factory_table.slots, media_device_statics_table.slots}, &media_device_kind, 1};
