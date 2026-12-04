/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* The methods of faces that have no twin to call, or a twin that does not do what UWP's does, written by hand: the generator puts them in
 * the faces' tables by name (MANUAL in scripts/generate-uwp-xaml.py).
 *
 * - OnLaunched: microsoft-ui-xaml passes its own LaunchActivatedEventArgs; an app's override of UWP's takes the application model's,
 *   which these carry when the app was activated as UWP, and which are made from their arguments otherwise.
 * - Window.Current: UWP's app has a window from the start, on its view's thread; a desktop process of microsoft-ui-xaml has none until it
 *   makes one. Each thread that asks gets one, made the first time and kept for the thread.
 * - Suspending, Resuming, LeavingBackground and EnteredBackground: a process of the desktop is never suspended nor sent to the background,
 *   so the handlers are taken and never called. */
#include "face.h"
#include <stddef.h>
#include <winstring.h>

static const GUID iid_unknown = {0x00000000, 0x0000, 0x0000, {0xc0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x46}};
static const GUID iid_inspectable = {0xaf86e2e0, 0xb12d, 0x4c6a, {0x9c, 0x5a, 0xd7, 0xaa, 0x65, 0x10, 0x1e, 0x90}};
static const GUID iid_activated = {0xcf651713, 0xcd08, 0x4fd8, {0xb6, 0x97, 0xa2, 0x81, 0xb6, 0x54, 0x4e, 0x2e}};
static const GUID iid_launch = {0xfbc93e26, 0xa14a, 0x4b4f, {0x82, 0xb0, 0x33, 0xbe, 0xd9, 0x20, 0xaf, 0x52}};
static const GUID iid_microsoft_launch = {0xd505cea9, 0x1bcb, 0x5b29, {0xa8, 0xbe, 0x94, 0x4e, 0x00, 0xf0, 0x6f, 0x78}};
static const GUID iid_window = {0x3276167d, 0xc9f6, 0x462d, {0x9d, 0xe2, 0xae, 0x4c, 0x1f, 0xd8, 0xc2, 0xe5}};
static const GUID iid_microsoft_window_factory = {0xf0441536, 0xafef, 0x5222, {0x91, 0x8f, 0x32, 0x4a, 0x9b, 0x2d, 0xec, 0x75}};

typedef HRESULT (STDMETHODCALLTYPE *string_getter)(void *, HSTRING *);
typedef HRESULT (STDMETHODCALLTYPE *object_getter)(void *, void **);
typedef HRESULT (STDMETHODCALLTYPE *object_taker)(void *, void *);
typedef HRESULT (STDMETHODCALLTYPE *composer)(void *, void *, void **, void **);

#define METHOD(object, slot, type) ((type)(*(void ***)(object))[slot])

/* The application model's arguments of a launch: ILaunchActivatedEventArgs and IActivatedEventArgs over one object.
 * Lifetime: it owns its copy of the arguments' string. */
struct launch {
	const void *const *launch_table;
	const void *const *activated_table;
	LONG refs;
	HSTRING arguments;
};

static struct launch *launch_of(void *iface, BOOL activated)
{
	return (struct launch *)((char *)iface - (activated ? offsetof(struct launch, activated_table) : 0));
}

static HRESULT launch_query(struct launch *self, REFIID iid, void **out)
{
	if (!memcmp(iid, &iid_unknown, sizeof(GUID)) || !memcmp(iid, &iid_inspectable, sizeof(GUID)) || !memcmp(iid, &iid_launch, sizeof(GUID)))
		*out = &self->launch_table;
	else if (!memcmp(iid, &iid_activated, sizeof(GUID)))
		*out = &self->activated_table;
	else {
		*out = NULL;
		return E_NOINTERFACE;
	}
	InterlockedIncrement(&self->refs);
	return S_OK;
}

static ULONG launch_drop(struct launch *self)
{
	const LONG left = InterlockedDecrement(&self->refs);
	if (!left) {
		WindowsDeleteString(self->arguments);
		HeapFree(GetProcessHeap(), 0, self);
	}
	return (ULONG)left;
}

static HRESULT STDMETHODCALLTYPE launch_query_launch(void *iface, REFIID iid, void **out) { return launch_query(launch_of(iface, FALSE), iid, out); }
static HRESULT STDMETHODCALLTYPE launch_query_activated(void *iface, REFIID iid, void **out) { return launch_query(launch_of(iface, TRUE), iid, out); }
static ULONG STDMETHODCALLTYPE launch_add_launch(void *iface) { return (ULONG)InterlockedIncrement(&launch_of(iface, FALSE)->refs); }
static ULONG STDMETHODCALLTYPE launch_add_activated(void *iface) { return (ULONG)InterlockedIncrement(&launch_of(iface, TRUE)->refs); }
static ULONG STDMETHODCALLTYPE launch_drop_launch(void *iface) { return launch_drop(launch_of(iface, FALSE)); }
static ULONG STDMETHODCALLTYPE launch_drop_activated(void *iface) { return launch_drop(launch_of(iface, TRUE)); }

static HRESULT STDMETHODCALLTYPE launch_iids(void *iface, ULONG *count, GUID **iids)
{
	*count = 0;
	*iids = NULL;
	return S_OK;
}

static HRESULT STDMETHODCALLTYPE launch_class_name(void *iface, HSTRING *name)
{
	static const WCHAR text[] = L"Windows.ApplicationModel.Activation.LaunchActivatedEventArgs";
	return WindowsCreateString(text, ARRAYSIZE(text) - 1, name);
}

static HRESULT STDMETHODCALLTYPE launch_trust(void *iface, int *level)
{
	*level = 0;
	return S_OK;
}

static HRESULT STDMETHODCALLTYPE launch_arguments(void *iface, HSTRING *out)
{
	return WindowsDuplicateString(launch_of(iface, FALSE)->arguments, out);
}

static HRESULT STDMETHODCALLTYPE launch_tile(void *iface, HSTRING *out)
{
	static const WCHAR text[] = L"App";
	return WindowsCreateString(text, ARRAYSIZE(text) - 1, out);
}

/* ActivationKind.Launch and ApplicationExecutionState.NotRunning: a desktop process starts once, from nothing. */
static HRESULT STDMETHODCALLTYPE launch_zero(void *iface, INT32 *out)
{
	*out = 0;
	return S_OK;
}

static HRESULT STDMETHODCALLTYPE launch_splash(void *iface, void **out)
{
	*out = NULL;
	return S_OK;
}

static const void *const launch_table[] = {(const void *)launch_query_launch, (const void *)launch_add_launch, (const void *)launch_drop_launch,
	(const void *)launch_iids, (const void *)launch_class_name, (const void *)launch_trust, (const void *)launch_arguments, (const void *)launch_tile};
static const void *const activated_table[] = {(const void *)launch_query_activated, (const void *)launch_add_activated,
	(const void *)launch_drop_activated, (const void *)launch_iids, (const void *)launch_class_name, (const void *)launch_trust,
	(const void *)launch_zero, (const void *)launch_zero, (const void *)launch_splash};

/* Microsoft.UI.Xaml.IApplicationOverrides.OnLaunched over the app's Windows.UI.Xaml.IApplicationOverrides: OnLaunched is its slot 7. */
HRESULT STDMETHODCALLTYPE manual_launched(struct face *self, void *arguments)
{
	void *target = self->targets[0], *microsoft = NULL, *uwp = NULL;
	HSTRING text = NULL;
	if (arguments && SUCCEEDED(IUnknown_QueryInterface((IUnknown *)arguments, &iid_microsoft_launch, &microsoft))) {
		METHOD(microsoft, 6, string_getter)(microsoft, &text);
		METHOD(microsoft, 7, object_getter)(microsoft, &uwp);
		face_release(microsoft);
	}
	if (!uwp) {
		struct launch *made = HeapAlloc(GetProcessHeap(), 0, sizeof *made);
		if (!made) {
			WindowsDeleteString(text);
			return E_OUTOFMEMORY;
		}
		made->launch_table = launch_table;
		made->activated_table = activated_table;
		made->refs = 1;
		made->arguments = text;
		text = NULL;
		uwp = &made->launch_table;
	}
	WindowsDeleteString(text);
	const HRESULT result = METHOD(target, 7, object_taker)(target, uwp);
	face_release(uwp);
	return result;
}

/* Windows.UI.Xaml.IWindowStatics.get_Current. Lifetime: the thread's window keeps one reference for as long as the process runs. */
HRESULT STDMETHODCALLTYPE manual_window_current(struct face *self, void **out)
{
	static const WCHAR name[] = L"Microsoft.UI.Xaml.Window";
	static LONG slot = (LONG)TLS_OUT_OF_INDEXES;
	if (!out)
		return E_POINTER;
	*out = NULL;
	if (slot == (LONG)TLS_OUT_OF_INDEXES) {
		const DWORD made = TlsAlloc();
		if (InterlockedCompareExchange(&slot, (LONG)made, (LONG)TLS_OUT_OF_INDEXES) != (LONG)TLS_OUT_OF_INDEXES)
			TlsFree(made);
	}
	void *window = TlsGetValue((DWORD)slot);
	if (!window) {
		void *factory = NULL, *maker = NULL, *inner = NULL, *instance = NULL;
		HRESULT result = xaml_factory(name, ARRAYSIZE(name) - 1, &factory);
		if (SUCCEEDED(result))
			result = IUnknown_QueryInterface((IUnknown *)factory, &iid_microsoft_window_factory, &maker);
		face_release(factory);
		if (SUCCEEDED(result))
			result = METHOD(maker, 6, composer)(maker, NULL, &inner, &instance);
		face_release(maker);
		face_release(inner);
		if (SUCCEEDED(result))
			result = face_cross_out(instance, &iid_window, &window);
		if (FAILED(result))
			return result;
		TlsSetValue((DWORD)slot, window);
	}
	IUnknown_AddRef((IUnknown *)window);
	*out = window;
	return S_OK;
}

HRESULT STDMETHODCALLTYPE manual_event_add(struct face *self, void *handler, INT64 *token)
{
	static LONG64 next;
	if (!token)
		return E_POINTER;
	*token = InterlockedIncrement64(&next);
	return S_OK;
}

HRESULT STDMETHODCALLTYPE manual_event_remove(struct face *self, INT64 token)
{
	return S_OK;
}

/* RequiresPointerMode: whether the app asks for a pointer on Xbox, where it would otherwise be moved by focus; kept and given back. */
static LONG pointer_mode;

HRESULT STDMETHODCALLTYPE manual_pointer_mode_get(struct face *self, INT32 *out)
{
	if (!out)
		return E_POINTER;
	*out = pointer_mode;
	return S_OK;
}

HRESULT STDMETHODCALLTYPE manual_pointer_mode_put(struct face *self, INT32 value)
{
	InterlockedExchange(&pointer_mode, value);
	return S_OK;
}
