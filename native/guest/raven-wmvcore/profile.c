/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Profiles: the streams of a file with their types, whether an open file has them or a program puts them together. */
#include "wmvcore.h"

typedef struct {
	IWMStreamConfig face;
	IWMMediaProps types;
	LONG references;
	WORD number;
	DWORD bits_per_second, window;
	WCHAR *name, *connection;
	WM_MEDIA_TYPE *type;
} config;

static config *of_types(IWMMediaProps *self) { return CONTAINING_RECORD(self, config, types); }

static HRESULT WINAPI config_query(IWMStreamConfig *self, REFIID iid, void **out)
{
	*out = same(iid, &IID_IUnknown) || same(iid, &IID_IWMStreamConfig) ? (void *)self : same(iid, &IID_IWMMediaProps) ? (void *)&((config *)self)->types : NULL;
	if (!*out)
		return E_NOINTERFACE;
	IWMStreamConfig_AddRef(self);
	return S_OK;
}
static ULONG WINAPI config_reference(IWMStreamConfig *self) { return (ULONG)InterlockedIncrement(&((config *)self)->references); }
static ULONG WINAPI config_release(IWMStreamConfig *face)
{
	config *const self = (config *)face;
	const LONG left = InterlockedDecrement(&self->references);
	if (!left) {
		LocalFree(self->name);
		LocalFree(self->connection);
		clear_type(self->type);
		LocalFree(self);
	}
	return (ULONG)left;
}
static HRESULT WINAPI config_kind(IWMStreamConfig *self, GUID *out)
{
	if (!out)
		return E_INVALIDARG;
	*out = ((config *)self)->type->majortype;
	return S_OK;
}
static HRESULT WINAPI config_number(IWMStreamConfig *self, WORD *out)
{
	if (!out)
		return E_INVALIDARG;
	*out = ((config *)self)->number;
	return S_OK;
}
static HRESULT WINAPI config_set_number(IWMStreamConfig *self, WORD number)
{
	if (!number || number > MOST_STREAMS)
		return NS_E_NO_STREAM;
	((config *)self)->number = number;
	return S_OK;
}
static HRESULT short_text(const WCHAR *text, WCHAR *to, WORD *room)
{
	DWORD size = room ? *room : 0;
	const HRESULT status = give_text(text ? text : L"", to, room ? &size : NULL);
	if (room)
		*room = (WORD)size;
	return status;
}
static HRESULT keep_text(WCHAR **place, const WCHAR *text)
{
	WCHAR *const made = text ? copy_text(text) : NULL;
	if (!made)
		return text ? E_OUTOFMEMORY : E_INVALIDARG;
	LocalFree(*place);
	*place = made;
	return S_OK;
}
static HRESULT WINAPI config_name(IWMStreamConfig *self, WCHAR *to, WORD *room) { return short_text(((config *)self)->name, to, room); }
static HRESULT WINAPI config_set_name(IWMStreamConfig *self, const WCHAR *name) { return keep_text(&((config *)self)->name, name); }
static HRESULT WINAPI config_connection(IWMStreamConfig *self, WCHAR *to, WORD *room) { return short_text(((config *)self)->connection, to, room); }
static HRESULT WINAPI config_set_connection(IWMStreamConfig *self, const WCHAR *name) { return keep_text(&((config *)self)->connection, name); }
static HRESULT WINAPI config_rate(IWMStreamConfig *self, DWORD *out)
{
	if (!out)
		return E_INVALIDARG;
	*out = ((config *)self)->bits_per_second;
	return S_OK;
}
static HRESULT WINAPI config_set_rate(IWMStreamConfig *self, DWORD rate)
{
	((config *)self)->bits_per_second = rate;
	return S_OK;
}
static HRESULT WINAPI config_window(IWMStreamConfig *self, DWORD *out)
{
	if (!out)
		return E_INVALIDARG;
