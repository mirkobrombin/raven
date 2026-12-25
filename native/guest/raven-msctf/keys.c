/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Keys on their way to text services: the one in the foreground is asked, and some keys stand for commands. */
#include "manager.h"

MANAGER_UNKNOWN(keys, ITfKeystrokeMgr_iface, ITfKeystrokeMgr)

static manager *self_of(ITfKeystrokeMgr *iface) { return OWNER(manager, ITfKeystrokeMgr_iface, iface); }

static key_sink *sink_of(const manager *self, TfClientId from)
{
	for (ULONG index = 0; index < self->key_sink_count; ++index)
		if (self->key_sinks[index].client == from)
			return &self->key_sinks[index];
	return NULL;
}

static HRESULT WINAPI keys_listen(ITfKeystrokeMgr *iface, TfClientId from, ITfKeyEventSink *sink, BOOL foreground)
{
	manager *const self = self_of(iface);
	ITfKeyEventSink *found;
	if (!from || !sink || !manager_known(self, from))
		return E_INVALIDARG;
	if (sink_of(self, from))
		return CONNECT_E_ADVISELIMIT;
	if (FAILED(CALL(sink, QueryInterface, &IID_ITfKeyEventSink, (void **)&found)))
		return CONNECT_E_CANNOTCONNECT;
	key_sink *const place = grow((void **)&self->key_sinks, &self->key_sink_count, &self->key_sink_room, sizeof *place);
	if (!place) {
		CALL(found, Release);
		return E_OUTOFMEMORY;
	}
	*place = (key_sink){from, found};
	if (foreground) {
		const key_sink *const before = sink_of(self, self->foreground);
		if (before)
			CALL(before->sink, OnSetFocus, FALSE);
		self->foreground = from;
		CALL(found, OnSetFocus, TRUE);
	}
	return S_OK;
}

static HRESULT WINAPI keys_deafen(ITfKeystrokeMgr *iface, TfClientId from)
{
	manager *const self = self_of(iface);
	key_sink *const place = sink_of(self, from);
	if (!place)
		return CONNECT_E_NOCONNECTION;
	ITfKeyEventSink *const sink = place->sink;
	*place = self->key_sinks[--self->key_sink_count];
	if (self->foreground == from)
		self->foreground = 0;
	CALL(sink, Release);
	return S_OK;
}

static HRESULT WINAPI keys_foreground(ITfKeystrokeMgr *iface, CLSID *out)
{
	const manager *const self = self_of(iface);
	const client *const from = manager_known(self, self->foreground);
	if (!out)
		return E_INVALIDARG;
	*out = from ? from->class : (CLSID){0};
	return from ? S_OK : S_FALSE;
}

static BOOL same_key(const TF_PRESERVEDKEY *one, const TF_PRESERVEDKEY *other) { return one->uVKey == other->uVKey && one->uModifiers == other->uModifiers; }

/* Whether the modifiers that are down are the ones the key wants. */
static BOOL modifiers_fit(UINT wanted, BOOL up)
{
	static const struct {
		UINT any, left, right, left_key, right_key;
	} known[] = {{TF_MOD_ALT, TF_MOD_LALT, TF_MOD_RALT, VK_LMENU, VK_RMENU}, {TF_MOD_CONTROL, TF_MOD_LCONTROL, TF_MOD_RCONTROL, VK_LCONTROL, VK_RCONTROL},
		{TF_MOD_SHIFT, TF_MOD_LSHIFT, TF_MOD_RSHIFT, VK_LSHIFT, VK_RSHIFT}};
	if (((wanted & TF_MOD_ON_KEYUP) != 0) != up)
		return FALSE;
	for (UINT index = 0; index < COUNT(known) && !(wanted & TF_MOD_IGNORE_ALL_MODIFIER); ++index) {
		const BOOL left = GetKeyState(known[index].left_key) < 0, right = GetKeyState(known[index].right_key) < 0;
		if (wanted & known[index].any ? !left && !right : left != !!(wanted & known[index].left) || right != !!(wanted & known[index].right))
			return FALSE;
	}
	return TRUE;
}
