/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* The input method of the desktop as a text service: what one composes there is written into the document that has the focus. Documents whose
 * program brought no text of its own are left to the messages of input methods. */
#include "document.h"

#include <imm.h>

#define SETTLE (-2)

/* What the desktop's input method did, as user32 hands it on: both texts follow. A cursor of SETTLE settles what is there. */
typedef struct {
	DWORD committed, preedit;
	LONG cursor_begin, cursor_end;
	WCHAR text[1];
} host_update;

typedef BOOL (WINAPI *composer)(HWND window, const host_update *update, RECT *area);

/* How the parts of a composition look, by what they are. */
static const GUID looks[3] = {
	{0x5f1b2c50, 0x7e0d, 0x4d53, {0x9a, 0x41, 0x2d, 0x0c, 0x61, 0x57, 0x3e, 0x01}},
	{0x5f1b2c50, 0x7e0d, 0x4d53, {0x9a, 0x41, 0x2d, 0x0c, 0x61, 0x57, 0x3e, 0x02}},
	{0x5f1b2c50, 0x7e0d, 0x4d53, {0x9a, 0x41, 0x2d, 0x0c, 0x61, 0x57, 0x3e, 0x03}},
};
enum { LOOK_INPUT, LOOK_TARGET, LOOK_CONVERTED };

/* What is being composed on this thread. */
typedef struct {
	const context *where;
	ITfComposition *composition;
} composing;

static DWORD slot = TLS_OUT_OF_INDEXES;

static composing *mine(void)
{
	composing *self = TlsGetValue(slot);
	if (!self && (self = ALLOC(sizeof *self)))
		TlsSetValue(slot, self);
	return self;
}

static void let_go(composing *self)
{
	ITfComposition *const before = self->composition;
	self->composition = NULL;
	self->where = NULL;
	if (before)
		CALL(before, Release);
}

void bridge_forget(const context *self)
{
	composing *const own = slot == TLS_OUT_OF_INDEXES ? NULL : TlsGetValue(slot);
	if (own && own->where == self)
		let_go(own);
}

/* The program may end the composition by itself, for instance when one clicks somewhere else. */
static HRESULT WINAPI sink_query(ITfCompositionSink *iface, REFIID riid, void **out)
{
	static const interface_place places[] = {{&IID_IUnknown, 0}, {&IID_ITfCompositionSink, 0}};
	return find_interface(iface, places, COUNT(places), riid, out);
}

static ULONG WINAPI sink_add(ITfCompositionSink *iface) { return 2; }
static ULONG WINAPI sink_release(ITfCompositionSink *iface) { return 1; }

static HRESULT WINAPI sink_ended(ITfCompositionSink *iface, TfEditCookie cookie, ITfComposition *which)
{
	composing *const self = mine();
	if (self && self->composition == which) {
		let_go(self);
		/* The input method of the desktop forgets it too. */
		ImmNotifyIME(ImmGetContext(GetFocus()), NI_COMPOSITIONSTR, CPS_CANCEL, 0);
	}
	return S_OK;
}

static ITfCompositionSinkVtbl sink_methods = {sink_query, sink_add, sink_release, sink_ended};
static ITfCompositionSink sink = {&sink_methods};

/* ---- the change, in a session of the context ---- */

typedef struct {
	ITfEditSession ITfEditSession_iface;
	LONG references;
	context *where;
	RECT area;
	BOOL has_area;
	host_update update;
} work;
