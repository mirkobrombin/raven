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

/* Asks the service in the foreground whether it wants a key, or gives it one. A key that stands for a command is the service's anyway. */
static HRESULT pass_key(manager *self, WPARAM key, LPARAM lparam, BOOL up, BOOL test, BOOL *eaten)
{
	if (!eaten)
		return E_INVALIDARG;
	*eaten = FALSE;
	context *const where = self->focus ? document_top(self->focus) : NULL;
	if (!where)
		return S_OK;
	FOR_LISTENERS(ITfKeyTraceEventSink, trace, &self->sinks, &IID_ITfKeyTraceEventSink)
		if (test && up)
			CALL(trace, OnKeyTraceUp, key, lparam);
		else if (test)
			CALL(trace, OnKeyTraceDown, key, lparam);
	for (ULONG index = 0; index < self->kept_count; ++index)
		if (self->kept[index].key.uVKey == key && modifiers_fit(self->kept[index].key.uModifiers, up)) {
			const key_sink *const keeper = sink_of(self, self->kept[index].client);
			const GUID command = self->kept[index].command;
			*eaten = keeper != NULL;
			return keeper && !test ? CALL(keeper->sink, OnPreservedKey, &where->ITfContext_iface, &command, eaten) : S_OK;
		}
	const key_sink *const asked = sink_of(self, self->foreground);
	if (!asked)
		return S_OK;
	ITfKeyEventSink *const sink = asked->sink;
	CALL(sink, AddRef);
	const HRESULT result = test && up ? CALL(sink, OnTestKeyUp, &where->ITfContext_iface, key, lparam, eaten) :
		test ? CALL(sink, OnTestKeyDown, &where->ITfContext_iface, key, lparam, eaten) :
		up ? CALL(sink, OnKeyUp, &where->ITfContext_iface, key, lparam, eaten) : CALL(sink, OnKeyDown, &where->ITfContext_iface, key, lparam, eaten);
	CALL(sink, Release);
	return result;
}

static HRESULT WINAPI keys_test_down(ITfKeystrokeMgr *iface, WPARAM key, LPARAM lparam, BOOL *eaten) { return pass_key(self_of(iface), key, lparam, FALSE, TRUE, eaten); }
static HRESULT WINAPI keys_test_up(ITfKeystrokeMgr *iface, WPARAM key, LPARAM lparam, BOOL *eaten) { return pass_key(self_of(iface), key, lparam, TRUE, TRUE, eaten); }
static HRESULT WINAPI keys_down(ITfKeystrokeMgr *iface, WPARAM key, LPARAM lparam, BOOL *eaten) { return pass_key(self_of(iface), key, lparam, FALSE, FALSE, eaten); }
static HRESULT WINAPI keys_up(ITfKeystrokeMgr *iface, WPARAM key, LPARAM lparam, BOOL *eaten) { return pass_key(self_of(iface), key, lparam, TRUE, FALSE, eaten); }

/* ---- keys that are commands ---- */

static kept_key *kept_of(manager *self, REFGUID command, const TF_PRESERVEDKEY *key)
{
	for (ULONG index = 0; index < self->kept_count; ++index)
		if ((!command || IsEqualGUID(&self->kept[index].command, command)) && (!key || same_key(&self->kept[index].key, key)))
			return &self->kept[index];
	return NULL;
}

static HRESULT WINAPI keys_command(ITfKeystrokeMgr *iface, ITfContext *where, const TF_PRESERVEDKEY *key, GUID *out)
{
	if (!where || !key || !out)
		return E_INVALIDARG;
	const kept_key *const found = kept_of(self_of(iface), NULL, key);
	*out = found ? found->command : (GUID){0};
	return found ? S_OK : S_FALSE;
}

static HRESULT WINAPI keys_is_kept(ITfKeystrokeMgr *iface, REFGUID command, const TF_PRESERVEDKEY *key, BOOL *out)
{
	if (!command || !key || !out)
		return E_INVALIDARG;
	*out = kept_of(self_of(iface), command, key) != NULL;
	return *out ? S_OK : S_FALSE;
}

/* Only text services keep keys, not the program itself. */
static HRESULT WINAPI keys_keep(ITfKeystrokeMgr *iface, TfClientId from, REFGUID command, const TF_PRESERVEDKEY *key, const WCHAR *description, ULONG length)
{
	manager *const self = self_of(iface);
	if (!command || !key || !manager_known(self, from) || (!description && length))
		return E_INVALIDARG;
	if (kept_of(self, command, key))
		return TF_E_ALREADY_EXISTS;
	kept_key *const place = grow((void **)&self->kept, &self->kept_count, &self->kept_room, sizeof *place);
	if (!place)
		return E_OUTOFMEMORY;
	*place = (kept_key){from, *command, *key, SysAllocStringLen(description, length)};
	return S_OK;
}

static HRESULT WINAPI keys_drop(ITfKeystrokeMgr *iface, REFGUID command, const TF_PRESERVEDKEY *key)
{
	manager *const self = self_of(iface);
	if (!command || !key)
		return E_INVALIDARG;
	kept_key *const found = kept_of(self, command, key);
	if (!found)
		return CONNECT_E_NOCONNECTION;
	SysFreeString(found->description);
	*found = self->kept[--self->kept_count];
	return S_OK;
}

static HRESULT WINAPI keys_describe(ITfKeystrokeMgr *iface, REFGUID command, const WCHAR *description, ULONG length)
{
	if (!command || (!description && length))
		return E_INVALIDARG;
	kept_key *const found = kept_of(self_of(iface), command, NULL);
	if (!found)
		return E_INVALIDARG;
	SysFreeString(found->description);
	found->description = SysAllocStringLen(description, length);
	return S_OK;
}

static HRESULT WINAPI keys_description(ITfKeystrokeMgr *iface, REFGUID command, BSTR *out)
{
	if (!command || !out)
		return E_INVALIDARG;
	const kept_key *const found = kept_of(self_of(iface), command, NULL);
	*out = found ? SysAllocStringLen(found->description, SysStringLen(found->description)) : NULL;
	return found ? S_OK : E_INVALIDARG;
}

static HRESULT WINAPI keys_simulate(ITfKeystrokeMgr *iface, ITfContext *where, REFGUID command, BOOL *eaten)
{
	manager *const self = self_of(iface);
	if (!where || !command || !eaten)
		return E_INVALIDARG;
	*eaten = FALSE;
	const kept_key *const found = kept_of(self, command, NULL);
	const key_sink *const keeper = found ? sink_of(self, found->client) : NULL;
	return keeper ? CALL(keeper->sink, OnPreservedKey, where, command, eaten) : S_FALSE;
}

ITfKeystrokeMgrVtbl keys_methods = {keys_query, keys_add, keys_release, keys_listen, keys_deafen, keys_foreground, keys_test_down, keys_test_up, keys_down,
	keys_up, keys_command, keys_is_kept, keys_keep, keys_drop, keys_describe, keys_description, keys_simulate};

void keys_free(manager *self)
{
	for (ULONG index = 0; index < self->key_sink_count; ++index)
		CALL(self->key_sinks[index].sink, Release);
	for (ULONG index = 0; index < self->kept_count; ++index)
		SysFreeString(self->kept[index].description);
	FREE(self->key_sinks);
	FREE(self->kept);
}
