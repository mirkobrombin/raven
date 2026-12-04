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

