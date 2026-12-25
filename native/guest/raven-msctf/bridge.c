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

static void work_free(work *self)
{
	CALL(&self->where->ITfContext_iface, Release);
	FREE(self);
}

static const interface_place work_places[] = {{&IID_IUnknown, 0}, {&IID_ITfEditSession, 0}};

UNKNOWN(work, work, ITfEditSession_iface, ITfEditSession)

/* Where text goes when nothing is being composed. */
static HRESULT selected(context *where, TfEditCookie cookie, ITfRange **out)
{
	return CALL(&where->ITfInsertAtSelection_iface, InsertTextAtSelection, cookie, TF_IAS_QUERYONLY, NULL, 0, out);
}

static void put_cursor(context *where, TfEditCookie cookie, ITfRange *part, LONG begin, LONG end)
{
	ITfRange *place;
	LONG from, count;
	if (FAILED(CALL(part, Clone, &place)))
		return;
	CALL((ITfRangeACP *)place, GetExtent, &from, &count);
	begin = begin < 0 || begin > count ? count : begin;
	end = end < begin || end > count ? begin : end;
	CALL((ITfRangeACP *)place, SetExtent, from + begin, end - begin);
	CALL(&where->ITfContext_iface, SetSelection, cookie, 1, &(TF_SELECTION){place, {TF_AE_END, FALSE}});
	CALL(place, Release);
}

/* The part the cursor covers is the one being converted, the rest is converted already; without one all of it is typed text. */
static void show_as(context *where, TfEditCookie cookie, ITfRange *part, LONG begin, LONG end)
{
	ITfCategoryMgr *categories;
	ITfProperty *property;
	LONG from, count;
	if (FAILED(create_categories(NULL, &IID_ITfCategoryMgr, (void **)&categories)))
		return;
	CALL((ITfRangeACP *)part, GetExtent, &from, &count);
	const BOOL marked = begin >= 0 && end > begin && end <= count;
	const LONG places[4] = {0, marked ? begin : count, marked ? end : count, count};
	if (SUCCEEDED(CALL(&where->ITfContext_iface, GetProperty, &GUID_PROP_ATTRIBUTE, &property))) {
		for (UINT index = 0; index < 3; ++index) {
			ITfRange *piece;
			VARIANT value = {.vt = VT_I4};
			TfGuidAtom atom;
			if (places[index] == places[index + 1] || FAILED(CALL(part, Clone, &piece)))
				continue;
			CALL((ITfRangeACP *)piece, SetExtent, from + places[index], places[index + 1] - places[index]);
			CALL(categories, RegisterGUID, &looks[!marked ? LOOK_INPUT : index == 1 ? LOOK_TARGET : LOOK_CONVERTED], &atom);
			value.lVal = (LONG)atom;
			CALL(property, SetValue, cookie, piece, &value);
			CALL(piece, Release);
		}
		CALL(property, Release);
	}
	CALL(categories, Release);
}

/* The text of the composition becomes the one given and ends there. */
static void settle(composing *own, context *where, TfEditCookie cookie, const WCHAR *text, LONG length)
{
	ITfRange *part;
	ITfProperty *property;
	ITfComposition *const composition = own->composition;
	CALL(composition, AddRef);
	if (SUCCEEDED(CALL(composition, GetRange, &part))) {
		if (text)
			CALL(part, SetText, cookie, 0, text, length);
		if (SUCCEEDED(CALL(&where->ITfContext_iface, GetProperty, &GUID_PROP_ATTRIBUTE, &property))) {
			CALL(property, Clear, cookie, part);
			CALL(property, Release);
		}
		put_cursor(where, cookie, part, -1, -1);
		CALL(part, Release);
	}
	let_go(own);
	CALL(composition, EndComposition, cookie);
	CALL(composition, Release);
}

static void begin(composing *own, context *where, TfEditCookie cookie)
{
	ITfRange *part;
	if (FAILED(selected(where, cookie, &part)))
		return;
	CALL(&where->ITfContextOwnerCompositionServices_iface, StartComposition, cookie, part, &sink, &own->composition);
	own->where = own->composition ? where : NULL;
	CALL(part, Release);
}
