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
