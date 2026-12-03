/* SPDX-License-Identifier: MIT
 * See LICENSES/MIT.txt.
 */
/* Windows.Media.Devices.MediaDevice uses the MMDevice enumerator's default endpoints. The default device change events keep
 * their handlers but are not raised, because the runtime's defaults do not change. */
#include "object.h"
#include "../raven-media/endpoint_path.h"
#include <mmdeviceapi.h>

static const IID iid_media_device = {0xaa2d9a40, 0x909f, 0x4bba, {0xbf, 0x8b, 0x0c, 0x0d, 0x29, 0x6f, 0x14, 0xf0}};
static const CLSID clsid_device_enumerator = {0xbcde0395, 0xe52f, 0x467c, {0x8e, 0x3d, 0xc4, 0x57, 0x92, 0x91, 0x69, 0x2e}};
static const IID iid_device_enumerator = {0xa95664d2, 0x9614, 0x4f35, {0xa7, 0x46, 0xde, 0x8d, 0xb6, 0x36, 0x17, 0xe6}};
static const WCHAR video_class[] = L"{e5323777-f976-4f5b-9b55-b94699c46e44}";
struct subscriptions {
	SRWLOCK lock;
	struct subscription *first;
};

struct subscription {
	struct subscription *next;
	IUnknown *handler;
	INT64 token;
};

static struct subscriptions capture_changed, render_changed;
static LONG64 next_subscription DECLSPEC_ALIGN(8);

static HRESULT selector(const WCHAR *interface_class, HSTRING *out)
{
	if (!out)
		return E_POINTER;
	WCHAR text[200] = L"System.Devices.InterfaceClassGuid:=\"";
	lstrcatW(text, interface_class);
	lstrcatW(text, L"\" AND System.Devices.InterfaceEnabled:=System.StructuredQueryType.Boolean#True");
	return WindowsCreateString(text, (UINT32)lstrlenW(text), out);
}

static HRESULT WINAPI capture_selector(void *iface, HSTRING *out) { return selector(audio_capture_class, out); }
static HRESULT WINAPI render_selector(void *iface, HSTRING *out) { return selector(audio_render_class, out); }
static HRESULT WINAPI video_selector(void *iface, HSTRING *out) { return selector(video_class, out); }

/* AudioDeviceRole.Default and Communications map to eConsole and eCommunications. A missing endpoint gives an empty string. */
static HRESULT default_device(EDataFlow flow, INT32 role, HSTRING *out)
{
	IMMDeviceEnumerator *enumerator = NULL;
	IMMDevice *device = NULL;
	WCHAR *id = NULL;
	if (!out)
		return E_POINTER;
	*out = NULL;
	if (role != 0 && role != 1)
		return E_INVALIDARG;
	HRESULT result = CoCreateInstance(&clsid_device_enumerator, NULL, CLSCTX_ALL, &iid_device_enumerator, (void **)&enumerator);
	if (FAILED(result))
		return result;
	result = enumerator->lpVtbl->GetDefaultAudioEndpoint(enumerator, flow, role ? eCommunications : eConsole, &device);
	enumerator->lpVtbl->Release(enumerator);
	if (result == HRESULT_FROM_WIN32(ERROR_NOT_FOUND))
		return S_OK;
	if (FAILED(result))
		return result;
	result = device->lpVtbl->GetId(device, &id);
	device->lpVtbl->Release(device);
	if (SUCCEEDED(result) && id) {
		const WCHAR *interface_class = audio_interface_class(flow == eCapture);
		const size_t length = audio_path_length(id, interface_class);
		WCHAR *path = ALLOC((length + 1) * sizeof *path);
		if (path) {
			audio_path_write(path, id, interface_class);
			result = WindowsCreateString(path, (UINT32)length, out);
			FREE(path);
		} else
			result = E_OUTOFMEMORY;
	}
	if (id)
		CoTaskMemFree(id);
	return result;
}

static HRESULT WINAPI default_capture(void *iface, INT32 role, HSTRING *out) { return default_device(eCapture, role, out); }
static HRESULT WINAPI default_render(void *iface, INT32 role, HSTRING *out) { return default_device(eRender, role, out); }
/* The static factory is agile. Only list manipulation is locked: a delegate can reenter during AddRef or Release. */
static HRESULT subscribe(struct subscriptions *list, IUnknown *handler, INT64 *token)
{
	if (!handler || !token)
		return E_INVALIDARG;
	struct subscription *entry = ALLOC(sizeof *entry);
	if (!entry)
		return E_OUTOFMEMORY;
	reference(entry->handler = handler);
	entry->token = InterlockedIncrement64(&next_subscription);
	AcquireSRWLockExclusive(&list->lock);
	entry->next = list->first;
	list->first = entry;
	*token = entry->token;
	ReleaseSRWLockExclusive(&list->lock);
	return S_OK;
}

static HRESULT unsubscribe(struct subscriptions *list, INT64 token)
{
	AcquireSRWLockExclusive(&list->lock);
	struct subscription **link = &list->first;
	while (*link && (*link)->token != token)
		link = &(*link)->next;
	struct subscription *entry = *link;
	if (entry)
		*link = entry->next;
	ReleaseSRWLockExclusive(&list->lock);
	if (entry) {
		release(entry->handler);
		FREE(entry);
	}
	return S_OK;
}

static HRESULT WINAPI add_capture_changed(void *iface, void *handler, INT64 *token) { return subscribe(&capture_changed, handler, token); }
static HRESULT WINAPI remove_capture_changed(void *iface, INT64 token) { return unsubscribe(&capture_changed, token); }
static HRESULT WINAPI add_render_changed(void *iface, void *handler, INT64 *token) { return subscribe(&render_changed, handler, token); }
static HRESULT WINAPI remove_render_changed(void *iface, INT64 token) { return unsubscribe(&render_changed, token); }

TABLE(media_device_factory_table, 0, FACTORY);
TABLE(media_device_statics_table, 1, INSPECTABLE, (const void *)capture_selector, (const void *)render_selector,
	(const void *)video_selector, (const void *)default_capture, (const void *)default_render, (const void *)add_capture_changed,
	(const void *)remove_capture_changed, (const void *)add_render_changed, (const void *)remove_render_changed);
static const struct face_iid media_device_iids[] = {{&iid_factory, 0}, {&iid_media_device, 1}, {NULL, 0}};
static const struct kind media_device_kind = {"MediaDevice", L"Windows.Media.Devices.MediaDevice", media_device_iids, NULL};
struct object media_device_class = {{media_device_factory_table.slots, media_device_statics_table.slots}, &media_device_kind, 1};
