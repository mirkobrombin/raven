/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* What the header of an open file says: attributes, markers, scripts, codecs, languages. Nothing of it can be changed here. */
#include "wmvcore.h"

static film *of_header(IWMHeaderInfo3 *self) { return CONTAINING_RECORD(self, film, header_face); }

static HRESULT short_text(const WCHAR *text, WCHAR *to, WORD *room)
{
	DWORD size = room ? *room : 0;
	const HRESULT status = give_text(text ? text : L"", to, room ? &size : NULL);
	if (room)
		*room = (WORD)min(size, 0xffff);
	return status == NS_E_SDK_BUFFERTOOSMALL ? ASF_BUFFER_TOO_SMALL : status;
}

static HRESULT give_value(const attribute *item, WMT_ATTR_DATATYPE *type, BYTE *value, DWORD *length)
{
	const DWORD room = *length;
	if (type)
		*type = item->type;
	*length = item->length;
	if (!value)
		return S_OK;
	if (room < item->length)
		return ASF_BUFFER_TOO_SMALL;
	memcpy(value, item->value, item->length);
	return S_OK;
}

/* The attribute at a place among those of a stream; 0xffff asks for those of all of them. */
static const attribute *attribute_at(const header *self, WORD stream, WORD index)
{
	WORD at;
	for (at = 0; at < self->attribute_count; ++at)
		if ((stream == 0xffff || self->attributes[at].stream == stream) && !index--)
			return &self->attributes[at];
	return NULL;
}
static WORD attribute_count(const header *self, WORD stream)
{
	WORD count = 0;
	while (attribute_at(self, stream, count))
		++count;
	return count;
}

static HRESULT WINAPI info_query(IWMHeaderInfo3 *self, REFIID iid, void **out) { return IUnknown_QueryInterface(of_header(self)->outer, iid, out); }
static ULONG WINAPI info_reference(IWMHeaderInfo3 *self) { return IUnknown_AddRef(of_header(self)->outer); }
static ULONG WINAPI info_release(IWMHeaderInfo3 *self) { return IUnknown_Release(of_header(self)->outer); }

static HRESULT WINAPI info_count(IWMHeaderInfo3 *self, WORD stream, WORD *out)
{
	const film *const mine = of_header(self);
	if (!out)
		return E_INVALIDARG;
	if (!mine->opened)
		return NS_E_INVALID_REQUEST;
	*out = attribute_count(&mine->header, stream);
	return S_OK;
}
static HRESULT WINAPI info_at_ex(IWMHeaderInfo3 *self, WORD stream, WORD index, WCHAR *name, WORD *name_room, WMT_ATTR_DATATYPE *type, WORD *language,
	BYTE *value, DWORD *length)
{
	const film *const mine = of_header(self);
	const attribute *const item = attribute_at(&mine->header, stream, index);
	HRESULT status;
	if (!name_room || !length)
		return E_INVALIDARG;
	if (!mine->opened)
		return NS_E_INVALID_REQUEST;
	if (!item)
		return E_INVALIDARG;
	if (language)
		*language = item->language;
	status = short_text(item->name, name, name_room);
	return FAILED(status) ? status : give_value(item, type, value, length);
}
static HRESULT WINAPI info_at(IWMHeaderInfo3 *self, WORD index, WORD *stream, WCHAR *name, WORD *name_room, WMT_ATTR_DATATYPE *type, BYTE *value, WORD *length)
{
	DWORD size = length ? *length : 0;
	const HRESULT status = info_at_ex(self, stream ? *stream : 0, index, name, name_room, type, NULL, value, length ? &size : NULL);
	if (length)
		*length = (WORD)min(size, 0xffff);
	return status;
}
static HRESULT WINAPI info_named(IWMHeaderInfo3 *self, WORD *stream, const WCHAR *name, WMT_ATTR_DATATYPE *type, BYTE *value, WORD *length)
{
	const film *const mine = of_header(self);
	const attribute *item;
	WORD index;
	if (!name || !length)
		return E_INVALIDARG;
	if (!mine->opened)
		return NS_E_INVALID_REQUEST;
	for (index = 0; (item = attribute_at(&mine->header, stream ? *stream : 0, index)); ++index)
		if (!lstrcmpiW(item->name, name)) {
			DWORD size = *length;
			const HRESULT status = give_value(item, type, value, &size);
			*length = (WORD)min(size, 0xffff);
			if (stream)
				*stream = item->stream;
			return status;
		}
	return ASF_NOT_FOUND;
}
static HRESULT WINAPI info_indices(IWMHeaderInfo3 *self, WORD stream, const WCHAR *name, WORD *language, WORD *indices, WORD *count)
{
	const film *const mine = of_header(self);
	const attribute *item;
	WORD index, found = 0;
	if (!count)
		return E_INVALIDARG;
	if (!mine->opened)
		return NS_E_INVALID_REQUEST;
	for (index = 0; (item = attribute_at(&mine->header, stream, index)); ++index)
		if ((!name || !lstrcmpiW(item->name, name)) && (!language || item->language == *language)) {
			if (indices && found < *count)
				indices[found] = index;
			++found;
		}
	index = *count;
	*count = found;
	return indices && index < found ? ASF_BUFFER_TOO_SMALL : S_OK;
}

static HRESULT WINAPI info_set(IWMHeaderInfo3 *self, WORD stream, const WCHAR *name, WMT_ATTR_DATATYPE type, const BYTE *value, WORD length)
{
	return NS_E_ATTRIBUTE_READ_ONLY;
}
static HRESULT WINAPI info_modify(IWMHeaderInfo3 *self, WORD stream, WORD index, WMT_ATTR_DATATYPE type, WORD language, const BYTE *value, DWORD length)
{
	return NS_E_ATTRIBUTE_READ_ONLY;
}
static HRESULT WINAPI info_add(IWMHeaderInfo3 *self, WORD stream, const WCHAR *name, WORD *index, WMT_ATTR_DATATYPE type, WORD language, const BYTE *value,
	DWORD length)
{
	return NS_E_ATTRIBUTE_READ_ONLY;
}
static HRESULT WINAPI info_delete(IWMHeaderInfo3 *self, WORD stream, WORD index) { return NS_E_ATTRIBUTE_READ_ONLY; }

static HRESULT WINAPI info_markers(IWMHeaderInfo3 *self, WORD *out)
{
	if (!out)
		return E_INVALIDARG;
	*out = of_header(self)->header.marker_count;
	return S_OK;
}
static HRESULT WINAPI info_marker(IWMHeaderInfo3 *self, WORD index, WCHAR *name, WORD *room, QWORD *time)
{
	const header *const mine = &of_header(self)->header;
	if (index >= mine->marker_count)
		return E_INVALIDARG;
	if (time)
		*time = mine->markers[index].time;
	return room ? short_text(mine->markers[index].name, name, room) : S_OK;
}
static HRESULT WINAPI info_add_marker(IWMHeaderInfo3 *self, LPCWSTR_WMSDK_TYPE_SAFE name, QWORD time) { return NS_E_INVALID_REQUEST; }
static HRESULT WINAPI info_remove(IWMHeaderInfo3 *self, WORD index) { return NS_E_INVALID_REQUEST; }
static HRESULT WINAPI info_scripts(IWMHeaderInfo3 *self, WORD *out)
{
	if (!out)
		return E_INVALIDARG;
	*out = of_header(self)->header.script_count;
	return S_OK;
}
static HRESULT WINAPI info_script(IWMHeaderInfo3 *self, WORD index, WCHAR *kind, WORD *kind_room, WCHAR *command, WORD *command_room, QWORD *time)
{
	const header *const mine = &of_header(self)->header;
	HRESULT status = S_OK;
	if (index >= mine->script_count)
		return E_INVALIDARG;
	if (time)
		*time = mine->scripts[index].time;
	if (kind_room)
		status = short_text(mine->scripts[index].kind, kind, kind_room);
	return FAILED(status) || !command_room ? status : short_text(mine->scripts[index].name, command, command_room);
}
static HRESULT WINAPI info_add_script(IWMHeaderInfo3 *self, LPCWSTR_WMSDK_TYPE_SAFE kind, LPCWSTR_WMSDK_TYPE_SAFE command, QWORD time)
{
	return NS_E_INVALID_REQUEST;
}
static HRESULT WINAPI info_codecs(IWMHeaderInfo3 *self, DWORD *out)
{
	if (!out)
		return E_INVALIDARG;
	*out = of_header(self)->header.codec_count;
	return S_OK;
}
static HRESULT WINAPI info_codec(IWMHeaderInfo3 *self, DWORD index, WORD *name_room, WCHAR *name, WORD *description_room, WCHAR *description,
	WMT_CODEC_INFO_TYPE *type, WORD *size, BYTE *data)
{
	const header *const mine = &of_header(self)->header;
	const codec *item;
	HRESULT status = S_OK;
	WORD room;
	if (index >= mine->codec_count)
		return E_INVALIDARG;
	item = &mine->codecs[index];
	if (type)
		*type = item->type;
	if (name_room)
		status = short_text(item->name, name, name_room);
	if (SUCCEEDED(status) && description_room)
		status = short_text(item->description, description, description_room);
	if (FAILED(status) || !size)
		return status;
	room = *size;
	*size = item->size;
	if (!data)
		return S_OK;
	if (room < item->size)
		return ASF_BUFFER_TOO_SMALL;
	memcpy(data, item->data, item->size);
	return S_OK;
}
static HRESULT WINAPI info_add_codec(IWMHeaderInfo3 *self, LPCWSTR_WMSDK_TYPE_SAFE name, LPCWSTR_WMSDK_TYPE_SAFE description, WMT_CODEC_INFO_TYPE type,
	WORD size, BYTE *data)
{
	return NS_E_INVALID_REQUEST;
}
const IWMHeaderInfo3Vtbl header_table = {info_query, info_reference, info_release, info_count, info_at, info_named, info_set, info_markers, info_marker,
	info_add_marker, info_remove, info_scripts, info_script, info_add_script, info_remove, info_codecs, info_codec, info_count, info_indices, info_at_ex,
	info_modify, info_add, info_delete, info_add_codec};

/* ---- the smaller faces ---- */

static film *of_language(IWMLanguageList *self) { return CONTAINING_RECORD(self, film, language_face); }
static HRESULT WINAPI language_query(IWMLanguageList *self, REFIID iid, void **out) { return IUnknown_QueryInterface(of_language(self)->outer, iid, out); }
static ULONG WINAPI language_reference(IWMLanguageList *self) { return IUnknown_AddRef(of_language(self)->outer); }
static ULONG WINAPI language_release(IWMLanguageList *self) { return IUnknown_Release(of_language(self)->outer); }
static HRESULT WINAPI language_count(IWMLanguageList *self, WORD *out)
{
	if (!out)
		return E_INVALIDARG;
	*out = 1;
	return S_OK;
}
static HRESULT WINAPI language_details(IWMLanguageList *self, WORD index, WCHAR *to, WORD *room)
{
	WCHAR name[LOCALE_NAME_MAX_LENGTH];
	if (index || !room)
		return E_INVALIDARG;
	GetUserDefaultLocaleName(name, ARRAYSIZE(name));
	return short_text(name, to, room);
}
static HRESULT WINAPI language_add(IWMLanguageList *self, LPCWSTR_WMSDK_TYPE_SAFE name, WORD *index) { return NS_E_INVALID_REQUEST; }
const IWMLanguageListVtbl language_table = {language_query, language_reference, language_release, language_count, language_details, language_add};

static film *of_packet(IWMPacketSize2 *self) { return CONTAINING_RECORD(self, film, packet_face); }
static HRESULT WINAPI packet_query(IWMPacketSize2 *self, REFIID iid, void **out) { return IUnknown_QueryInterface(of_packet(self)->outer, iid, out); }
static ULONG WINAPI packet_reference(IWMPacketSize2 *self) { return IUnknown_AddRef(of_packet(self)->outer); }
static ULONG WINAPI packet_release(IWMPacketSize2 *self) { return IUnknown_Release(of_packet(self)->outer); }
static HRESULT WINAPI packet_most(IWMPacketSize2 *self, DWORD *out)
{
	if (!out)
		return E_INVALIDARG;
	*out = of_packet(self)->header.largest_packet;
	return S_OK;
}
static HRESULT WINAPI packet_least(IWMPacketSize2 *self, DWORD *out)
{
	if (!out)
		return E_INVALIDARG;
	*out = 0;
	return S_OK;
}
static HRESULT WINAPI packet_set(IWMPacketSize2 *self, DWORD size) { return NS_E_INVALID_REQUEST; }
const IWMPacketSize2Vtbl packet_table = {packet_query, packet_reference, packet_release, packet_most, packet_set, packet_least, packet_set};

static film *of_timecode(IWMReaderTimecode *self) { return CONTAINING_RECORD(self, film, timecode_face); }
static HRESULT WINAPI timecode_query(IWMReaderTimecode *self, REFIID iid, void **out) { return IUnknown_QueryInterface(of_timecode(self)->outer, iid, out); }
static ULONG WINAPI timecode_reference(IWMReaderTimecode *self) { return IUnknown_AddRef(of_timecode(self)->outer); }
static ULONG WINAPI timecode_release(IWMReaderTimecode *self) { return IUnknown_Release(of_timecode(self)->outer); }
static HRESULT WINAPI timecode_count(IWMReaderTimecode *self, WORD stream, WORD *out)
{
	if (!out)
		return E_INVALIDARG;
	*out = 0;
	return S_OK;
}
static HRESULT WINAPI timecode_bounds(IWMReaderTimecode *self, WORD stream, WORD range, DWORD *start, DWORD *end) { return E_INVALIDARG; }
const IWMReaderTimecodeVtbl timecode_table = {timecode_query, timecode_reference, timecode_release, timecode_count, timecode_bounds};
