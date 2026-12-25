/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
#pragma once

#include "document.h"

/* A text service, or the program itself, that takes part. */
typedef struct {
	CLSID class;
	TfClientId id;
} client;

typedef struct {
	HWND window;
	document *document;
} window_place;

typedef struct {
	TfClientId client;
	IID iid;
	IUnknown *sink;
} single_sink;

typedef struct {
	DWORD id;
	ITfUIElement *element;
} shown_element;

/* A key that a text service keeps for a command of its own. */
typedef struct {
	TfClientId client;
	GUID command;
	TF_PRESERVEDKEY key;
	BSTR description;
} kept_key;

typedef struct {
	TfClientId client;
	ITfKeyEventSink *sink;
} key_sink;

struct manager {
	ITfThreadMgrEx ITfThreadMgrEx_iface;
	LONG references;
	ITfSource ITfSource_iface;
	ITfSourceSingle ITfSourceSingle_iface;
	ITfKeystrokeMgr ITfKeystrokeMgr_iface;
	ITfMessagePump ITfMessagePump_iface;
	ITfClientId ITfClientId_iface;
	ITfUIElementMgr ITfUIElementMgr_iface;
	ITfCompartmentMgr ITfCompartmentMgr_iface;
	ULONG activations;
	DWORD flags;
	TfClientId client, foreground;
	document *focus, *standing;
	HWND window;
	HHOOK hook;
	compartments values;
	listeners sinks;
	document **documents;
	ULONG document_count, document_room;
	window_place *places;
	ULONG place_count, place_room;
	client *clients;
	ULONG client_count, client_room;
	single_sink *singles;
	ULONG single_count, single_room;
	shown_element *elements;
	ULONG element_count, element_room;
	kept_key *kept;
	ULONG kept_count, kept_room;
	key_sink *key_sinks;
	ULONG key_sink_count, key_sink_room;
};

HRESULT manager_find(manager *self, REFIID riid, void **out);
ULONG manager_add(manager *self);
ULONG manager_release(manager *self);
const client *manager_known(const manager *self, TfClientId id);

#define MANAGER_UNKNOWN(prefix, member, interface_type) \
	static HRESULT WINAPI prefix##_query(interface_type *iface, REFIID riid, void **out) { return manager_find(OWNER(manager, member, iface), riid, out); } \
	static ULONG WINAPI prefix##_add(interface_type *iface) { return manager_add(OWNER(manager, member, iface)); } \
	static ULONG WINAPI prefix##_release(interface_type *iface) { return manager_release(OWNER(manager, member, iface)); }

/* Keys, keys.c. */
extern ITfKeystrokeMgrVtbl keys_methods;
void keys_free(manager *self);
