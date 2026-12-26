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
	*out = ((config *)self)->window;
	return S_OK;
}
static HRESULT WINAPI config_set_window(IWMStreamConfig *self, DWORD window)
{
	((config *)self)->window = window;
	return S_OK;
}
static const IWMStreamConfigVtbl config_table = {config_query, config_reference, config_release, config_kind, config_number, config_set_number, config_name,
	config_set_name, config_connection, config_set_connection, config_rate, config_set_rate, config_window, config_set_window};

static HRESULT WINAPI types_query(IWMMediaProps *self, REFIID iid, void **out) { return config_query(&of_types(self)->face, iid, out); }
static ULONG WINAPI types_reference(IWMMediaProps *self) { return config_reference(&of_types(self)->face); }
static ULONG WINAPI types_release(IWMMediaProps *self) { return config_release(&of_types(self)->face); }
static HRESULT WINAPI types_kind(IWMMediaProps *self, GUID *out) { return config_kind(&of_types(self)->face, out); }
static HRESULT WINAPI types_type(IWMMediaProps *self, WM_MEDIA_TYPE *to, DWORD *size) { return give_type(of_types(self)->type, to, size); }
static HRESULT WINAPI types_set_type(IWMMediaProps *self, WM_MEDIA_TYPE *type)
{
	WM_MEDIA_TYPE *const made = type ? copy_type(type) : NULL;
	if (!made)
		return type ? E_OUTOFMEMORY : E_POINTER;
	clear_type(of_types(self)->type);
	of_types(self)->type = made;
	return S_OK;
}
static const IWMMediaPropsVtbl types_table = {types_query, types_reference, types_release, types_kind, types_type, types_set_type};

static HRESULT make_config(WORD number, const WM_MEDIA_TYPE *type, DWORD bits_per_second, IWMStreamConfig **out)
{
	config *const self = LocalAlloc(LPTR, sizeof *self);
	if (!self || !type || !(self->type = copy_type(type))) {
		LocalFree(self);
		return E_OUTOFMEMORY;
	}
	self->face.lpVtbl = (IWMStreamConfigVtbl *)&config_table;
	self->types.lpVtbl = (IWMMediaPropsVtbl *)&types_table;
	self->references = 1;
	self->number = number;
	self->bits_per_second = bits_per_second;
	self->window = 3000;
	*out = &self->face;
	return S_OK;
}

/* ---- the profile ---- */

static HRESULT WINAPI profile_query(IWMProfile3 *self, REFIID iid, void **out) { return IUnknown_QueryInterface(((profile *)self)->outer, iid, out); }
static ULONG WINAPI profile_reference(IWMProfile3 *self) { return IUnknown_AddRef(((profile *)self)->outer); }
static ULONG WINAPI profile_release(IWMProfile3 *self) { return IUnknown_Release(((profile *)self)->outer); }
static HRESULT WINAPI profile_version(IWMProfile3 *self, WMT_VERSION *out)
{
	if (!out)
		return E_INVALIDARG;
	*out = WMT_VER_9_0;
	return S_OK;
}
static HRESULT WINAPI profile_name(IWMProfile3 *self, WCHAR *to, DWORD *room) { return give_text(((profile *)self)->name ? ((profile *)self)->name : L"", to, room); }
static HRESULT WINAPI profile_set_name(IWMProfile3 *self, const WCHAR *name) { return keep_text(&((profile *)self)->name, name); }
static HRESULT WINAPI profile_description(IWMProfile3 *self, WCHAR *to, DWORD *room)
{
	return give_text(((profile *)self)->description ? ((profile *)self)->description : L"", to, room);
}
static HRESULT WINAPI profile_set_description(IWMProfile3 *self, const WCHAR *text) { return keep_text(&((profile *)self)->description, text); }
static HRESULT WINAPI profile_count(IWMProfile3 *self, DWORD *out)
{
	if (!out)
		return E_INVALIDARG;
	*out = ((profile *)self)->count;
	return S_OK;
}
static HRESULT WINAPI profile_stream(IWMProfile3 *self, DWORD index, IWMStreamConfig **out)
{
	if (!out || index >= ((profile *)self)->count)
		return E_INVALIDARG;
	*out = ((profile *)self)->streams[index];
	IWMStreamConfig_AddRef(*out);
	return S_OK;
}
static DWORD place_of(const profile *self, WORD number)
{
	DWORD index;
	for (index = 0; index < self->count && ((config *)self->streams[index])->number != number; ++index)
		;
	return index;
}
static HRESULT WINAPI profile_numbered(IWMProfile3 *self, WORD number, IWMStreamConfig **out)
{
	const DWORD index = place_of((profile *)self, number);
	return !out ? E_INVALIDARG : index == ((profile *)self)->count ? NS_E_NO_STREAM : profile_stream(self, index, out);
}
static HRESULT WINAPI profile_remove_numbered(IWMProfile3 *face, WORD number)
{
	profile *const self = (profile *)face;
	DWORD index = place_of(self, number);
	if (index == self->count)
		return NS_E_NO_STREAM;
	IWMStreamConfig_Release(self->streams[index]);
	for (--self->count; index < self->count; ++index)
		self->streams[index] = self->streams[index + 1];
	return S_OK;
}
static HRESULT WINAPI profile_remove(IWMProfile3 *self, IWMStreamConfig *stream)
{
	WORD number = 0;
	const HRESULT status = stream ? IWMStreamConfig_GetStreamNumber(stream, &number) : E_INVALIDARG;
	return FAILED(status) ? status : profile_remove_numbered(self, number);
}

/* The profile keeps what the stream says now; what the program changes in its own object later needs another call. */
static HRESULT copy_config(IWMStreamConfig *from, IWMStreamConfig **out)
{
	const config *const self = (const config *)from;
	HRESULT status;
	if (!from || from->lpVtbl != &config_table)
		return E_INVALIDARG;
	if (FAILED(status = make_config(self->number, self->type, self->bits_per_second, out)))
		return status;
	((config *)*out)->window = self->window;
	if (self->name)
		keep_text(&((config *)*out)->name, self->name);
	if (self->connection)
		keep_text(&((config *)*out)->connection, self->connection);
	return S_OK;
}
static HRESULT WINAPI profile_add(IWMProfile3 *face, IWMStreamConfig *stream)
{
	profile *const self = (profile *)face;
	IWMStreamConfig *made;
	const HRESULT status = copy_config(stream, &made);
	if (FAILED(status))
		return status;
	if (!((config *)made)->number || self->count == MOST_STREAMS || place_of(self, ((config *)made)->number) < self->count) {
		IWMStreamConfig_Release(made);
		return NS_E_INVALID_STREAM;
	}
	self->streams[self->count++] = made;
	return S_OK;
}
static HRESULT WINAPI profile_change(IWMProfile3 *face, IWMStreamConfig *stream)
{
	profile *const self = (profile *)face;
	IWMStreamConfig *made;
	const HRESULT status = copy_config(stream, &made);
	DWORD index;
	if (FAILED(status))
		return status;
	if ((index = place_of(self, ((config *)made)->number)) == self->count) {
		IWMStreamConfig_Release(made);
		return NS_E_NO_STREAM;
	}
	IWMStreamConfig_Release(self->streams[index]);
	self->streams[index] = made;
	return S_OK;
}
static HRESULT WINAPI profile_create(IWMProfile3 *face, REFGUID kind, IWMStreamConfig **out)
{
	const profile *const self = (profile *)face;
	WM_MEDIA_TYPE type = {0};
	WORD number = 1;
	if (!out || !kind)
		return E_INVALIDARG;
	while (place_of(self, number) < self->count)
		++number;
	type.majortype = *kind;
	return make_config(number, &type, 0, out);
}

static HRESULT WINAPI profile_none(IWMProfile3 *self, DWORD *out)
{
	if (!out)
		return E_INVALIDARG;
	*out = 0;
	return S_OK;
}
static HRESULT WINAPI profile_exclusion(IWMProfile3 *self, DWORD index, IWMMutualExclusion **out) { return E_INVALIDARG; }
static HRESULT WINAPI profile_change_exclusion(IWMProfile3 *self, IWMMutualExclusion *exclusion) { return E_NOTIMPL; }
static HRESULT WINAPI profile_new_exclusion(IWMProfile3 *self, IWMMutualExclusion **out) { return E_NOTIMPL; }
static HRESULT WINAPI profile_id(IWMProfile3 *self, GUID *out)
{
	if (!out)
		return E_INVALIDARG;
	memset(out, 0, sizeof *out);
	return S_OK;
}
static HRESULT WINAPI profile_storage(IWMProfile3 *self, WMT_STORAGE_FORMAT *out)
{
	if (!out)
		return E_INVALIDARG;
	*out = ((profile *)self)->storage;
	return S_OK;
}
static HRESULT WINAPI profile_set_storage(IWMProfile3 *self, WMT_STORAGE_FORMAT storage)
{
	((profile *)self)->storage = storage;
	return S_OK;
}
static HRESULT WINAPI profile_sharing(IWMProfile3 *self, DWORD index, IWMBandwidthSharing **out) { return E_INVALIDARG; }
static HRESULT WINAPI profile_change_sharing(IWMProfile3 *self, IWMBandwidthSharing *sharing) { return E_NOTIMPL; }
static HRESULT WINAPI profile_new_sharing(IWMProfile3 *self, IWMBandwidthSharing **out) { return E_NOTIMPL; }
static HRESULT WINAPI profile_priority(IWMProfile3 *self, IWMStreamPrioritization **out) { return NS_E_INVALID_REQUEST; }
static HRESULT WINAPI profile_set_priority(IWMProfile3 *self, IWMStreamPrioritization *priority) { return E_NOTIMPL; }
static HRESULT WINAPI profile_remove_priority(IWMProfile3 *self) { return S_OK; }
static HRESULT WINAPI profile_new_priority(IWMProfile3 *self, IWMStreamPrioritization **out) { return E_NOTIMPL; }
static HRESULT WINAPI profile_packets(IWMProfile3 *self, QWORD duration, QWORD *out)
{
	QWORD bits = 0;
	DWORD index;
	if (!out)
		return E_INVALIDARG;
	for (index = 0; index < ((profile *)self)->count; ++index)
		bits += ((config *)((profile *)self)->streams[index])->bits_per_second;
	*out = duration / 10000000 * bits / 8 / 3200 + 1;
	return S_OK;
}
static const IWMProfile3Vtbl profile_table = {profile_query, profile_reference, profile_release, profile_version, profile_name, profile_set_name,
	profile_description, profile_set_description, profile_count, profile_stream, profile_numbered, profile_remove, profile_remove_numbered, profile_add,
	profile_change, profile_create, profile_none, profile_exclusion, profile_change_exclusion, profile_change_exclusion, profile_new_exclusion, profile_id,
	profile_storage, profile_set_storage, profile_none, profile_sharing, profile_change_sharing, profile_change_sharing, profile_new_sharing, profile_priority,
	profile_set_priority, profile_remove_priority, profile_new_priority, profile_packets};

void begin_profile(profile *self, IUnknown *outer)
{
	memset(self, 0, sizeof *self);
	self->face.lpVtbl = (IWMProfile3Vtbl *)&profile_table;
	self->outer = outer;
	self->storage = WMT_Storage_Format_V1;
}

void empty_profile(profile *self)
{
	while (self->count) {
		IWMStreamConfig *const last = self->streams[--self->count];
		IWMStreamConfig_Release(last);
	}
	LocalFree(self->name);
	LocalFree(self->description);
	self->name = self->description = NULL;
}

HRESULT add_stream(profile *self, WORD number, const WM_MEDIA_TYPE *type, DWORD bits_per_second)
{
	const HRESULT status = self->count < MOST_STREAMS ? make_config(number, type, bits_per_second, &self->streams[self->count]) : E_FAIL;
	if (SUCCEEDED(status))
		++self->count;
	return status;
}

/* ---- a profile of its own, and the manager that makes one ---- */

typedef struct {
	IUnknown face;
	profile profile;
} own_profile;

static HRESULT WINAPI own_query(IUnknown *face, REFIID iid, void **out)
{
	own_profile *const self = (own_profile *)face;
	*out = same(iid, &IID_IUnknown) ? (void *)face :
		same(iid, &IID_IWMProfile) || same(iid, &IID_IWMProfile2) || same(iid, &IID_IWMProfile3) ? (void *)&self->profile.face : NULL;
	if (!*out)
		return E_NOINTERFACE;
	IUnknown_AddRef(face);
	return S_OK;
}
static ULONG WINAPI own_reference(IUnknown *self) { return (ULONG)InterlockedIncrement(&((own_profile *)self)->profile.references); }
static ULONG WINAPI own_release(IUnknown *face)
{
	own_profile *const self = (own_profile *)face;
	const LONG left = InterlockedDecrement(&self->profile.references);
	if (!left) {
		empty_profile(&self->profile);
		LocalFree(self);
	}
	return (ULONG)left;
}
static const IUnknownVtbl own_table = {own_query, own_reference, own_release};

typedef struct {
	IWMProfileManager2 face;
	IWMCodecInfo3 codecs;
	LONG references;
	WMT_VERSION version;
} manager;

static manager *of_codecs(IWMCodecInfo3 *self) { return CONTAINING_RECORD(self, manager, codecs); }

static HRESULT WINAPI manager_query(IWMProfileManager2 *self, REFIID iid, void **out)
{
	*out = same(iid, &IID_IUnknown) || same(iid, &IID_IWMProfileManager) || same(iid, &IID_IWMProfileManager2) ? (void *)self :
		same(iid, &IID_IWMCodecInfo) || same(iid, &IID_IWMCodecInfo2) || same(iid, &IID_IWMCodecInfo3) ? (void *)&((manager *)self)->codecs : NULL;
	if (!*out)
		return E_NOINTERFACE;
	IWMProfileManager2_AddRef(self);
	return S_OK;
}
static ULONG WINAPI manager_reference(IWMProfileManager2 *self) { return (ULONG)InterlockedIncrement(&((manager *)self)->references); }
static ULONG WINAPI manager_release(IWMProfileManager2 *self)
{
	const LONG left = InterlockedDecrement(&((manager *)self)->references);
	if (!left)
		LocalFree(self);
	return (ULONG)left;
}
static HRESULT WINAPI manager_empty(IWMProfileManager2 *self, WMT_VERSION version, IWMProfile **out)
{
	own_profile *const made = out ? LocalAlloc(LPTR, sizeof *made) : NULL;
	if (!made)
		return out ? E_OUTOFMEMORY : E_INVALIDARG;
	made->face.lpVtbl = (IUnknownVtbl *)&own_table;
	begin_profile(&made->profile, &made->face);
	made->profile.references = 1;
	*out = (IWMProfile *)&made->profile.face;
	return S_OK;
}
/* The profiles Windows brings are recipes for its encoders, which are not here. */
static HRESULT WINAPI manager_by_id(IWMProfileManager2 *self, REFGUID id, IWMProfile **out) { return NS_E_INVALIDPROFILE; }
static HRESULT WINAPI manager_by_data(IWMProfileManager2 *self, const WCHAR *data, IWMProfile **out) { return NS_E_INVALIDPROFILE; }
static HRESULT WINAPI manager_save(IWMProfileManager2 *self, IWMProfile *from, WCHAR *to, DWORD *room) { return E_NOTIMPL; }
static HRESULT WINAPI manager_count(IWMProfileManager2 *self, DWORD *out)
{
	if (!out)
		return E_INVALIDARG;
	*out = 0;
	return S_OK;
}
static HRESULT WINAPI manager_system(IWMProfileManager2 *self, DWORD index, IWMProfile **out) { return E_INVALIDARG; }
static HRESULT WINAPI manager_version(IWMProfileManager2 *self, WMT_VERSION *out)
{
	if (!out)
		return E_INVALIDARG;
	*out = ((manager *)self)->version;
	return S_OK;
}
static HRESULT WINAPI manager_set_version(IWMProfileManager2 *self, WMT_VERSION version)
{
	((manager *)self)->version = version;
	return S_OK;
}
static const IWMProfileManager2Vtbl manager_table = {manager_query, manager_reference, manager_release, manager_empty, manager_by_id, manager_by_data,
	manager_save, manager_count, manager_system, manager_version, manager_set_version};

static HRESULT WINAPI codecs_query(IWMCodecInfo3 *self, REFIID iid, void **out) { return manager_query(&of_codecs(self)->face, iid, out); }
static ULONG WINAPI codecs_reference(IWMCodecInfo3 *self) { return manager_reference(&of_codecs(self)->face); }
static ULONG WINAPI codecs_release(IWMCodecInfo3 *self) { return manager_release(&of_codecs(self)->face); }
static HRESULT WINAPI codecs_count(IWMCodecInfo3 *self, REFGUID kind, DWORD *out)
{
	if (!out)
		return E_INVALIDARG;
	*out = 0;
	return S_OK;
}
static HRESULT WINAPI codecs_formats(IWMCodecInfo3 *self, REFGUID kind, DWORD codec, DWORD *out) { return E_INVALIDARG; }
static HRESULT WINAPI codecs_format(IWMCodecInfo3 *self, REFGUID kind, DWORD codec, DWORD format, IWMStreamConfig **out) { return E_INVALIDARG; }
static HRESULT WINAPI codecs_name(IWMCodecInfo3 *self, REFGUID kind, DWORD codec, WCHAR *to, DWORD *room) { return E_INVALIDARG; }
static HRESULT WINAPI codecs_description(IWMCodecInfo3 *self, REFGUID kind, DWORD codec, DWORD format, IWMStreamConfig **out, WCHAR *to, DWORD *room)
{
	return E_INVALIDARG;
}
static HRESULT WINAPI codecs_format_property(IWMCodecInfo3 *self, REFGUID kind, DWORD codec, DWORD format, const WCHAR *name, WMT_ATTR_DATATYPE *type,
	BYTE *value, DWORD *size)
{
	return E_INVALIDARG;
}
static HRESULT WINAPI codecs_property(IWMCodecInfo3 *self, REFGUID kind, DWORD codec, const WCHAR *name, WMT_ATTR_DATATYPE *type, BYTE *value, DWORD *size)
{
	return E_INVALIDARG;
}
static HRESULT WINAPI codecs_set(IWMCodecInfo3 *self, REFGUID kind, DWORD codec, const WCHAR *name, WMT_ATTR_DATATYPE type, const BYTE *value, DWORD size)
{
	return E_INVALIDARG;
}
static const IWMCodecInfo3Vtbl codecs_table = {codecs_query, codecs_reference, codecs_release, codecs_count, codecs_formats, codecs_format, codecs_name,
	codecs_description, codecs_format_property, codecs_property, codecs_set, codecs_property};

HRESULT make_profile_manager(IWMProfileManager **out)
{
	manager *const self = LocalAlloc(LPTR, sizeof *self);
	if (!self)
		return E_OUTOFMEMORY;
	self->face.lpVtbl = (IWMProfileManager2Vtbl *)&manager_table;
	self->codecs.lpVtbl = (IWMCodecInfo3Vtbl *)&codecs_table;
	self->references = 1;
	self->version = WMT_VER_9_0;
	*out = (IWMProfileManager *)&self->face;
	return S_OK;
}
