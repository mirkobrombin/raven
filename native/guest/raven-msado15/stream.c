/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven msado15 component: the Stream, bytes or a text in one of the character sets, kept in memory. */
#include "ado.h"
#include <mlang.h>

static const CLSID language_class = {0x275c23e2, 0x3747, 0x11d0, {0x9f, 0xea, 0x00, 0xaa, 0x00, 0x3f, 0x86, 0x46}};
static const IID language_iid = {0x275c23e1, 0x3747, 0x11d0, {0x9f, 0xea, 0x00, 0xaa, 0x00, 0x3f, 0x86, 0x46}};

enum { PAGE_WIDE = 1200, PAGE_WIDE_SWAPPED = 1201 };

typedef struct {
	object base;
	IStream bytes;
	ADOStreamConstruction construction;
	BYTE *data;
	ULONG size, room, position;
	StreamTypeEnum type;
	ConnectModeEnum mode;
	LineSeparatorEnum separator;
	WCHAR *charset;
	UINT page;
	BOOL open;
} stream;

HRESULT open_file(const WCHAR *path, BOOL write, BOOL replace, IStream **out)
{
	*out = NULL;
	if (write && !replace && GetFileAttributesW(path) != INVALID_FILE_ATTRIBUTES)
		return fail(HRESULT_FROM_WIN32(ERROR_FILE_EXISTS));
	return SUCCEEDED(SHCreateStreamOnFileW(path, write ? STGM_CREATE | STGM_WRITE | STGM_SHARE_EXCLUSIVE : STGM_READ | STGM_SHARE_DENY_WRITE, out)) ? S_OK :
		fail(write ? adErrWriteFile : adErrOpeningFile);
}

/* the bytes */

static HRESULT make_room(stream *self, ULONG size)
{
	BYTE *grown;
	ULONG room;
	if (size <= self->room)
		return S_OK;
	if (size > 0x7fffffff)
		return E_OUTOFMEMORY;
	room = max(size, min(self->room * 2, 0x7fffffff));
	if (!(grown = allocate(room)))
		return E_OUTOFMEMORY;
	CopyMemory(grown, self->data, self->size);
	release_memory(self->data);
	self->data = grown;
	self->room = room;
	return S_OK;
}

static HRESULT put_bytes(stream *self, const void *from, ULONG count)
{
	if (count > 0x7fffffff - self->position)
		return E_OUTOFMEMORY;
	if (FAILED(make_room(self, self->position + count)))
		return E_OUTOFMEMORY;
	CopyMemory(self->data + self->position, from, count);
	self->position += count;
	self->size = max(self->size, self->position);
	return S_OK;
}

static HRESULT need_open(const stream *self) { return self->open ? S_OK : fail(adErrObjectClosed); }

static HRESULT need_type(const stream *self, StreamTypeEnum type)
{
	const HRESULT status = need_open(self);
	return FAILED(status) ? status : self->type == type ? S_OK : fail(adErrIllegalOperation);
}

/* the text */

static ULONG mark_of(const stream *self, BYTE *out)
{
	static const BYTE utf8[] = {0xef, 0xbb, 0xbf}, wide[] = {0xff, 0xfe}, swapped[] = {0xfe, 0xff};
	const BYTE *const from = self->page == CP_UTF8 ? utf8 : self->page == PAGE_WIDE ? wide : self->page == PAGE_WIDE_SWAPPED ? swapped : NULL;
	const ULONG count = self->page == CP_UTF8 ? 3 : from ? 2 : 0;
	CopyMemory(out, from, count);
	return count;
}

static void skip_mark(stream *self)
{
	BYTE mark[3];
	const ULONG count = mark_of(self, mark);
	if (!self->position && count && self->size >= count && !memcmp(self->data, mark, count))
		self->position = count;
}

/* How many bytes the character at a place takes. */
static ULONG width_at(const stream *self, ULONG place)
{
	const BYTE first = self->data[place];
	ULONG width = 1;
	if (self->page == PAGE_WIDE || self->page == PAGE_WIDE_SWAPPED)
		width = 2;
	else if (self->page == CP_UTF8)
		width = first < 0xc0 ? 1 : first < 0xe0 ? 2 : first < 0xf0 ? 3 : 4;
	else if (IsDBCSLeadByteEx(self->page, first))
		width = 2;
	return min(width, self->size - place);
}

static int decode(const stream *self, ULONG place, ULONG count, WCHAR *out, int room)
{
	ULONG index;
	if (self->page != PAGE_WIDE && self->page != PAGE_WIDE_SWAPPED)
		return MultiByteToWideChar(self->page, 0, (const char *)self->data + place, count, out, room);
	for (index = 0; out && index < count / 2; ++index)
		out[index] = self->page == PAGE_WIDE ? self->data[place + 2 * index] | self->data[place + 2 * index + 1] << 8 :
			self->data[place + 2 * index] << 8 | self->data[place + 2 * index + 1];
	return count / 2;
}

static HRESULT text_between(const stream *self, ULONG from, ULONG to, BSTR *out)
{
	const int length = to > from ? decode(self, from, to - from, NULL, 0) : 0;
	if (!(*out = SysAllocStringLen(NULL, length)))
		return E_OUTOFMEMORY;
	if (length)
		decode(self, from, to - from, *out, length);
	return S_OK;
}

static const WCHAR *line_end(const stream *self) { return self->separator == adLF ? L"\n" : self->separator == adCR ? L"\r" : L"\r\n"; }

/* The end of the line that begins at the position; `after` is where the next one begins. */
static ULONG find_line(const stream *self, ULONG *after)
{
	const WCHAR *const end = line_end(self);
	const int length = lstrlenW(end);
	ULONG place = self->position, start = place;
	int matched = 0;
	while (place < self->size) {
		const ULONG width = width_at(self, place);
		WCHAR units[4];
		const int count = decode(self, place, width, units, ARRAYSIZE(units));
		if (count == 1 && units[0] == end[matched]) {
			if (!matched++)
				start = place;
		} else {
			matched = count == 1 && units[0] == end[0];
			start = place;
		}
		place += width;
		if (matched == length) {
			*after = place;
			return start;
		}
	}
	return *after = self->size;
}

static HRESULT put_text(stream *self, const WCHAR *text, UINT length)
{
	HRESULT status = S_OK;
	if (!self->size) {
		BYTE mark[3];
		const ULONG count = mark_of(self, mark);
		status = put_bytes(self, mark, count);
	}
	if (!length || FAILED(status))
		return status;
	if (self->page == PAGE_WIDE)
		return put_bytes(self, text, length * sizeof(WCHAR));
	if (self->page == PAGE_WIDE_SWAPPED) {
		for (; length && SUCCEEDED(status); --length, ++text) {
			const BYTE pair[2] = {(BYTE)(*text >> 8), (BYTE)*text};
			status = put_bytes(self, pair, 2);
		}
		return status;
	}
	{
		const int count = WideCharToMultiByte(self->page, 0, text, length, NULL, 0, NULL, NULL);
		char *const bytes = allocate(max(count, 1));
		if (!bytes)
			return E_OUTOFMEMORY;
		WideCharToMultiByte(self->page, 0, text, length, bytes, count, NULL, NULL);
		status = put_bytes(self, bytes, count);
		release_memory(bytes);
	}
	return status;
}

static UINT page_of(const WCHAR *charset)
{
	static const struct {
		const WCHAR *name;
		UINT page;
	} known[] = {{L"Unicode", PAGE_WIDE}, {L"utf-16", PAGE_WIDE}, {L"unicodeFFFE", PAGE_WIDE_SWAPPED}, {L"utf-8", CP_UTF8}, {L"ascii", 20127}, {L"us-ascii", 20127},
		{L"windows-1252", 1252}, {L"iso-8859-1", 28591}, {L"_autodetect_all", CP_UTF8}, {L"x-ansi", CP_ACP}};
	IMultiLanguage *languages;
	MIMECSETINFO info;
	UINT page = 0;
	BSTR name;
	int index;
	for (index = 0; index < (int)ARRAYSIZE(known); ++index)
		if (!lstrcmpiW(charset, known[index].name))
			return known[index].page ? known[index].page : GetACP();
	if (SUCCEEDED(CoCreateInstance(&language_class, NULL, CLSCTX_INPROC_SERVER, &language_iid, (void **)&languages))) {
		if ((name = SysAllocString(charset)) && SUCCEEDED(languages->lpVtbl->GetCharsetInfo(languages, name, &info)))
			page = info.uiInternetEncoding;
		SysFreeString(name);
		languages->lpVtbl->Release(languages);
	}
	return page;
}

/* the members */

static void stream_end(object *base)
{
	stream *const self = (stream *)base;
	release_memory(self->data);
	release_memory(self->charset);
	release_memory(self);
}

static HRESULT stream_more(object *base, REFIID riid, void **out)
{
	stream *const self = (stream *)base;
	*out = IsEqualGUID(riid, &IID_IStream) || IsEqualGUID(riid, &IID_ISequentialStream) ? (void *)&self->bytes :
		IsEqualGUID(riid, &IID_ADOStreamConstruction) ? (void *)&self->construction : NULL;
	return S_OK;
}

static const kind stream_kind = {"Stream", {&IID__Stream}, stream_end, stream_more, -1, NULL, 0xf};

static HRESULT give_number(LONG number, LONG *out)
{
	if (!out)
		return E_POINTER;
	*out = number;
	return S_OK;
}

static HRESULT WINAPI stream_get_Size(_ADOStream *face, ADO_LONGPTR *out)
{
	const stream *const self = (stream *)face;
	const HRESULT status = need_open(self);
	if (!out)
		return E_POINTER;
	*out = self->size;
	return status;
}

static HRESULT WINAPI stream_get_EOS(_ADOStream *face, VARIANT_BOOL *out)
{
	const stream *const self = (stream *)face;
	const HRESULT status = need_open(self);
	if (!out)
		return E_POINTER;
	*out = self->position >= self->size ? VARIANT_TRUE : VARIANT_FALSE;
	return status;
}

static HRESULT WINAPI stream_get_Position(_ADOStream *face, ADO_LONGPTR *out)
{
	const stream *const self = (stream *)face;
	const HRESULT status = need_open(self);
	if (!out)
		return E_POINTER;
	*out = self->position;
	return status;
}

static HRESULT WINAPI stream_put_Position(_ADOStream *face, ADO_LONGPTR position)
{
	stream *const self = (stream *)face;
	const HRESULT status = need_open(self);
	if (FAILED(status))
		return status;
	if (position < 0 || position > 0x7fffffff)
		return fail(adErrInvalidArgument);
	if ((ULONG)position > self->size) {
		if (FAILED(make_room(self, (ULONG)position)))
			return E_OUTOFMEMORY;
		ZeroMemory(self->data + self->size, (ULONG)position - self->size);
		self->size = (ULONG)position;
	}
	self->position = (ULONG)position;
	return S_OK;
}

static HRESULT WINAPI stream_get_Type(_ADOStream *face, StreamTypeEnum *out) { return give_number(((stream *)face)->type, (LONG *)out); }

static HRESULT WINAPI stream_put_Type(_ADOStream *face, StreamTypeEnum type)
{
	stream *const self = (stream *)face;
	if (type != adTypeBinary && type != adTypeText)
		return fail(adErrInvalidArgument);
	if (self->open && self->position)
		return fail(adErrIllegalOperation);
	self->type = type;
	return S_OK;
}

static HRESULT WINAPI stream_get_LineSeparator(_ADOStream *face, LineSeparatorEnum *out) { return give_number(((stream *)face)->separator, (LONG *)out); }

static HRESULT WINAPI stream_put_LineSeparator(_ADOStream *face, LineSeparatorEnum separator)
{
	if (separator != adCRLF && separator != adLF && separator != adCR)
		return fail(adErrInvalidArgument);
	((stream *)face)->separator = separator;
	return S_OK;
}

static HRESULT WINAPI stream_get_State(_ADOStream *face, ObjectStateEnum *out)
{
	return give_number(((stream *)face)->open ? adStateOpen : adStateClosed, (LONG *)out);
}

static HRESULT WINAPI stream_get_Mode(_ADOStream *face, ConnectModeEnum *out) { return give_number(((stream *)face)->mode, (LONG *)out); }

static HRESULT WINAPI stream_put_Mode(_ADOStream *face, ConnectModeEnum mode)
{
	stream *const self = (stream *)face;
	if (self->open)
		return fail(adErrObjectOpen);
	self->mode = mode;
	return S_OK;
}

static HRESULT WINAPI stream_get_Charset(_ADOStream *face, BSTR *out)
{
	return !out ? E_POINTER : (*out = text_of(((stream *)face)->charset)) ? S_OK : E_OUTOFMEMORY;
}

static HRESULT WINAPI stream_put_Charset(_ADOStream *face, BSTR name)
{
	stream *const self = (stream *)face;
	const UINT page = page_of(name ? name : L"");
	WCHAR *made;
	if (self->open && self->position)
		return fail(adErrIllegalOperation);
	if (!page || !(made = copy_text(name)))
		return fail(adErrInvalidArgument);
	release_memory(self->charset);
	self->charset = made;
	self->page = page;
	return S_OK;
}

static HRESULT WINAPI stream_Read(_ADOStream *face, long count, VARIANT *out)
{
	stream *const self = (stream *)face;
	const HRESULT status = need_type(self, adTypeBinary);
	ULONG left;
	if (!out)
		return E_POINTER;
	VariantInit(out);
	if (FAILED(status))
		return status;
	if (count < adReadAll)
		return fail(adErrInvalidArgument);
	left = self->size - min(self->position, self->size);
	if (count >= 0 && (ULONG)count < left)
		left = count;
	if (!left) {
		V_VT(out) = VT_NULL;
		return S_OK;
	}
	if (!(V_ARRAY(out) = SafeArrayCreateVector(VT_UI1, 0, left)))
		return E_OUTOFMEMORY;
	V_VT(out) = VT_ARRAY | VT_UI1;
	CopyMemory(V_ARRAY(out)->pvData, self->data + self->position, left);
	self->position += left;
	return S_OK;
}

static void empty(stream *self)
{
	release_memory(self->data);
	self->data = NULL;
	self->size = self->room = self->position = 0;
}

static HRESULT WINAPI stream_Open(_ADOStream *face, VARIANT source, ConnectModeEnum mode, StreamOpenOptionsEnum options, BSTR user, BSTR password)
{
	stream *const self = (stream *)face;
	if (self->open)
		return fail(adErrObjectOpen);
	/* The other sources are of providers for documents on the net, and there is none. */
	if (!is_missing(&source) && !(V_VT(&source) == VT_BSTR && !SysStringLen(V_BSTR(&source))))
		return fail(adErrFeatureNotAvailable);
	if (mode != adModeUnknown)
		self->mode = mode;
	empty(self);
	self->open = TRUE;
	return S_OK;
}

static HRESULT WINAPI stream_Close(_ADOStream *face)
{
	stream *const self = (stream *)face;
	const HRESULT status = need_open(self);
	if (FAILED(status))
		return status;
	empty(self);
	self->open = FALSE;
	return S_OK;
}

static HRESULT WINAPI stream_SkipLine(_ADOStream *face)
{
	stream *const self = (stream *)face;
	const HRESULT status = need_type(self, adTypeText);
	if (SUCCEEDED(status))
		find_line(self, &self->position);
	return status;
}

static HRESULT WINAPI stream_Write(_ADOStream *face, VARIANT buffer)
{
	stream *const self = (stream *)face;
	const SAFEARRAY *from;
	VARIANT given;
	HRESULT status = need_type(self, adTypeBinary);
	if (FAILED(status))
		return status;
	VariantInit(&given);
	if (FAILED(status = VariantCopyInd(&given, &buffer)))
		return status;
	from = V_VT(&given) == (VT_ARRAY | VT_UI1) ? V_ARRAY(&given) : NULL;
	status = from && from->cDims == 1 ? put_bytes(self, from->pvData, from->rgsabound[0].cElements) : fail(adErrInvalidArgument);
	VariantClear(&given);
	return status;
}

static HRESULT WINAPI stream_SetEOS(_ADOStream *face)
{
	stream *const self = (stream *)face;
	const HRESULT status = need_open(self);
	if (SUCCEEDED(status))
		self->size = self->position;
	return status;
}

static _StreamVtbl stream_methods;

static HRESULT WINAPI stream_CopyTo(_ADOStream *face, _ADOStream *target, ADO_LONGPTR count)
{
	stream *const self = (stream *)face;
	stream *into;
	ULONG end = self->position;
	HRESULT status = need_open(self);
	BSTR text;
	if (FAILED(status))
		return status;
	if (!target || (void *)((object *)target)->face.lpVtbl != (void *)&stream_methods || count < -1)
		return fail(adErrInvalidArgument);
	into = (stream *)target;
	if (FAILED(status = need_open(into)))
		return status;
	if (self->type == adTypeBinary) {
		end = count < 0 || count > (ADO_LONGPTR)(self->size - self->position) ? self->size : self->position + (ULONG)count;
		status = put_bytes(into, self->data + self->position, end - self->position);
	} else {
		if (into->type != adTypeText)
			return fail(adErrIllegalOperation);
		skip_mark(self);
		for (end = self->position; end < self->size && count; count -= count > 0)
			end += width_at(self, end);
		if (FAILED(status = text_between(self, self->position, end, &text)))
			return status;
		status = put_text(into, text, SysStringLen(text));
		SysFreeString(text);
	}
	self->position = end;
	return status;
}

static HRESULT WINAPI stream_Flush(_ADOStream *face) { return need_open((stream *)face); }

static HRESULT WINAPI stream_SaveToFile(_ADOStream *face, BSTR path, SaveOptionsEnum options)
{
	stream *const self = (stream *)face;
	ULONG written = 0;
	IStream *file;
	HRESULT status = need_open(self);
	if (FAILED(status))
		return status;
	if (!path || !*path)
		return fail(adErrInvalidArgument);
	if (!(options & adSaveCreateOverWrite) && GetFileAttributesW(path) != INVALID_FILE_ATTRIBUTES)
		return fail(adErrWriteFile);
	if (FAILED(status = open_file(path, TRUE, TRUE, &file)))
		return status;
	status = self->size ? IStream_Write(file, self->data, self->size, &written) : S_OK;
	IStream_Release(file);
	if (FAILED(status) || written != self->size)
		return fail(adErrWriteFile);
	self->position = 0;
	return S_OK;
}

static HRESULT WINAPI stream_LoadFromFile(_ADOStream *face, BSTR path)
{
	stream *const self = (stream *)face;
	HRESULT status = need_open(self);
	BYTE piece[4096];
	IStream *file;
	ULONG got;
	if (FAILED(status))
		return status;
	if (!path || !*path)
		return fail(adErrInvalidArgument);
	if (FAILED(status = open_file(path, FALSE, FALSE, &file)))
		return status;
	empty(self);
	while (SUCCEEDED(status) && SUCCEEDED(status = IStream_Read(file, piece, sizeof piece, &got)) && got)
		status = put_bytes(self, piece, got);
	IStream_Release(file);
	self->position = 0;
	return FAILED(status) && status != E_OUTOFMEMORY ? fail(adErrReadFile) : status;
}

static HRESULT WINAPI stream_ReadText(_ADOStream *face, long count, BSTR *out)
{
	stream *const self = (stream *)face;
	HRESULT status = need_type(self, adTypeText);
	ULONG end, after;
	if (!out)
		return E_POINTER;
	*out = NULL;
	if (FAILED(status))
		return status;
	if (count < adReadLine)
		return fail(adErrInvalidArgument);
	skip_mark(self);
	if (count == adReadLine) {
		end = find_line(self, &after);
	} else {
		for (after = self->position; count > 0 && after < self->size; --count)
			after += width_at(self, after);
		if (count == adReadAll)
			after = self->size;
		end = after;
	}
	if (SUCCEEDED(status = text_between(self, self->position, end, out)))
		self->position = after;
	return status;
}

static HRESULT WINAPI stream_WriteText(_ADOStream *face, BSTR text, StreamWriteEnum options)
{
	stream *const self = (stream *)face;
	HRESULT status = need_type(self, adTypeText);
	if (SUCCEEDED(status))
		status = put_text(self, text, SysStringLen(text));
	if (SUCCEEDED(status) && options == adWriteLine)
		status = put_text(self, line_end(self), lstrlenW(line_end(self)));
	return status;
}

static HRESULT WINAPI stream_Cancel(_ADOStream *face) { return S_OK; }

static _StreamVtbl stream_methods = {OBJECT_METHODS, stream_get_Size, stream_get_EOS, stream_get_Position, stream_put_Position, stream_get_Type,
	stream_put_Type, stream_get_LineSeparator, stream_put_LineSeparator, stream_get_State, stream_get_Mode, stream_put_Mode, stream_get_Charset,
	stream_put_Charset, stream_Read, stream_Open, stream_Close, stream_SkipLine, stream_Write, stream_SetEOS, stream_CopyTo, stream_Flush,
	stream_SaveToFile, stream_LoadFromFile, stream_ReadText, stream_WriteText, stream_Cancel};

/* the same bytes for other components */

OTHER_FACE(stream, bytes, IStream)

static HRESULT WINAPI bytes_Read(IStream *face, void *into, ULONG count, ULONG *got)
{
	stream *const self = CONTAINING_RECORD(face, stream, bytes);
	const ULONG left = self->size - min(self->position, self->size), given = min(left, count);
	CopyMemory(into, self->data + self->position, given);
	self->position += given;
	if (got)
		*got = given;
	return given == count ? S_OK : S_FALSE;
}

static HRESULT WINAPI bytes_Write(IStream *face, const void *from, ULONG count, ULONG *written)
{
	stream *const self = CONTAINING_RECORD(face, stream, bytes);
	/* What is written into a stream that nobody opened, as Recordset.Save does, opens it. */
	self->open = TRUE;
	const HRESULT status = put_bytes(self, from, count);
	if (written)
		*written = SUCCEEDED(status) ? count : 0;
	return status;
}

static HRESULT WINAPI bytes_Seek(IStream *face, LARGE_INTEGER by, DWORD origin, ULARGE_INTEGER *now)
{
	stream *const self = CONTAINING_RECORD(face, stream, bytes);
	const LONGLONG to = by.QuadPart + (origin == STREAM_SEEK_CUR ? self->position : origin == STREAM_SEEK_END ? self->size : 0);
	if (to < 0 || to > self->size || origin > STREAM_SEEK_END)
		return STG_E_INVALIDFUNCTION;
	self->position = (ULONG)to;
	if (now)
		now->QuadPart = to;
	return S_OK;
}

static HRESULT WINAPI bytes_SetSize(IStream *face, ULARGE_INTEGER size)
{
	stream *const self = CONTAINING_RECORD(face, stream, bytes);
	if (size.QuadPart > 0x7fffffff || FAILED(make_room(self, size.LowPart)))
		return STG_E_MEDIUMFULL;
	if (size.LowPart > self->size)
		ZeroMemory(self->data + self->size, size.LowPart - self->size);
	self->size = size.LowPart;
	self->position = min(self->position, self->size);
	return S_OK;
}

static HRESULT WINAPI bytes_CopyTo(IStream *face, IStream *into, ULARGE_INTEGER count, ULARGE_INTEGER *read, ULARGE_INTEGER *written)
{
	stream *const self = CONTAINING_RECORD(face, stream, bytes);
	const ULONG left = self->size - self->position, given = count.QuadPart < left ? count.LowPart : left;
	ULONG put = 0;
	const HRESULT status = given ? IStream_Write(into, self->data + self->position, given, &put) : S_OK;
	self->position += given;
	if (read)
		read->QuadPart = given;
	if (written)
		written->QuadPart = put;
	return status;
}

static HRESULT WINAPI bytes_Commit(IStream *face, DWORD flags) { return S_OK; }

static HRESULT WINAPI bytes_Revert(IStream *face) { return S_OK; }

static HRESULT WINAPI bytes_LockRegion(IStream *face, ULARGE_INTEGER from, ULARGE_INTEGER count, DWORD type) { return STG_E_INVALIDFUNCTION; }

static HRESULT WINAPI bytes_UnlockRegion(IStream *face, ULARGE_INTEGER from, ULARGE_INTEGER count, DWORD type) { return STG_E_INVALIDFUNCTION; }

static HRESULT WINAPI bytes_Stat(IStream *face, STATSTG *out, DWORD flags)
{
	if (!out)
		return E_POINTER;
	ZeroMemory(out, sizeof *out);
	out->type = STGTY_STREAM;
	out->cbSize.QuadPart = CONTAINING_RECORD(face, stream, bytes)->size;
	out->grfMode = STGM_READWRITE;
	return S_OK;
}

static HRESULT WINAPI bytes_Clone(IStream *face, IStream **out)
{
	if (out)
		*out = NULL;
	return E_NOTIMPL;
}

static IStreamVtbl bytes_methods = {bytes_QueryInterface, bytes_AddRef, bytes_Release, bytes_Read, bytes_Write, bytes_Seek, bytes_SetSize, bytes_CopyTo,
	bytes_Commit, bytes_Revert, bytes_LockRegion, bytes_UnlockRegion, bytes_Stat, bytes_Clone};

BOOL stream_take_text(IStream *into, const WCHAR *text, UINT length)
{
	stream *const self = CONTAINING_RECORD(into, stream, bytes);
	if (into->lpVtbl != &bytes_methods || self->type != adTypeText)
		return FALSE;
	self->open = TRUE;
	put_text(self, text, length);
	self->position = 0;
	return TRUE;
}

OTHER_DISPATCH(stream, construction, ADOStreamConstruction)

static HRESULT WINAPI construction_get_Stream(ADOStreamConstruction *face, IUnknown **out)
{
	stream *const self = CONTAINING_RECORD(face, stream, construction);
	if (!out)
		return E_POINTER;
	object_add(self);
	*out = (IUnknown *)&self->bytes;
	return S_OK;
}

static HRESULT WINAPI construction_put_Stream(ADOStreamConstruction *face, IUnknown *from)
{
	stream *const self = CONTAINING_RECORD(face, stream, construction);
	HRESULT status;
	BYTE piece[4096];
	IStream *known;
	ULONG got;
	if (!from || FAILED(IUnknown_QueryInterface(from, &IID_IStream, (void **)&known)))
		return fail(adErrInvalidArgument);
	empty(self);
	self->open = TRUE;
	while (SUCCEEDED(status = IStream_Read(known, piece, sizeof piece, &got)) && got && SUCCEEDED(status = put_bytes(self, piece, got)))
		;
	IStream_Release(known);
	self->position = 0;
	return FAILED(status) ? status : S_OK;
}

static ADOStreamConstructionVtbl construction_methods = {DISPATCH_METHODS(construction), construction_get_Stream, construction_put_Stream};

HRESULT stream_create(IUnknown *outer, REFIID riid, void **out)
{
	stream *const self = allocate(sizeof *self);
	HRESULT status;
	if (!self)
		return E_OUTOFMEMORY;
	object_start(&self->base, &stream_methods, &stream_kind, NULL);
	self->bytes.lpVtbl = &bytes_methods;
	self->construction.lpVtbl = &construction_methods;
	self->type = adTypeText;
	self->separator = adCRLF;
	self->page = PAGE_WIDE;
	status = (self->charset = copy_text(L"Unicode")) ? object_query(self, riid, out) : E_OUTOFMEMORY;
	object_drop(self);
	return status;
}
