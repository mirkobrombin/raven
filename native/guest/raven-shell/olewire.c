/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven shell component: how the stubs of a library write handles, data and interfaces into a call and read them back. Within a process a
 * handle to data is written as it is; for another process its data is. */
#define COBJMACROS
#include <windows.h>
#include <ole2.h>

#include "oleobject.h"

static ULONG aligned(ULONG at, ULONG to)
{
	return (at + to - 1) & ~(to - 1);
}

static BYTE *aligned_in(BYTE *at, ULONG to)
{
	return (BYTE *)(((ULONG_PTR)at + to - 1) & ~(ULONG_PTR)(to - 1));
}

static BYTE *put_number(BYTE *at, ULONG value)
{
	CopyMemory(at, &value, 4);
	return at + 4;
}

static BYTE *get_number(BYTE *at, ULONG *value)
{
	CopyMemory(value, at, 4);
	return at + 4;
}

static BOOL within_process(const ULONG *flags)
{
	return LOWORD(*flags) == MSHCTX_INPROC;
}

/* --- Handles of the desktop, which every process may use, and no other machine. --- */

#define DESKTOP_HANDLE(type) \
	ULONG __RPC_USER type##_UserSize(ULONG *flags, ULONG start, type *handle) \
	{ \
		if (LOWORD(*flags) == MSHCTX_DIFFERENTMACHINE) \
			RaiseException(RPC_S_INVALID_TAG, 0, 0, NULL); \
		return aligned(start, 4) + 8; \
	} \
	BYTE *__RPC_USER type##_UserMarshal(ULONG *flags, BYTE *buffer, type *handle) \
	{ \
		return put_number(put_number(aligned_in(buffer, 4), WDT_INPROC_CALL), (ULONG)(ULONG_PTR)*handle); \
	} \
	BYTE *__RPC_USER type##_UserUnmarshal(ULONG *flags, BYTE *buffer, type *handle) \
	{ \
		ULONG mark, value; \
		buffer = get_number(get_number(aligned_in(buffer, 4), &mark), &value); \
		if (mark != WDT_REMOTE_CALL && mark != WDT_INPROC_CALL) \
			RaiseException(RPC_S_INVALID_TAG, 0, 0, NULL); \
		*handle = (type)(LONG_PTR)(LONG)value; \
		return buffer; \
	} \
	void __RPC_USER type##_UserFree(ULONG *flags, type *handle) \
	{ \
	}

DESKTOP_HANDLE(HWND)
DESKTOP_HANDLE(HMENU)
DESKTOP_HANDLE(HACCEL)
DESKTOP_HANDLE(HBRUSH)
DESKTOP_HANDLE(HICON)
DESKTOP_HANDLE(HDC)

/* --- Handles to data. --- */

typedef enum { DATA_GLOBAL, DATA_BITMAP, DATA_PALETTE, DATA_METAFILE, DATA_PICTURE, DATA_ENHANCED } data_kind;

/* What a pointer inside the data is written as when there is something after it. */
#define POINTER_MARK 0x72657355

static BYTE *room_for(ULONG size)
{
	BYTE *room = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, size);
	if (!room)
		RaiseException(E_OUTOFMEMORY, 0, 0, NULL);
	return room;
}

/* The data as another process reads it, which follows the mark and the value of the handle. */
static BYTE *data_of(data_kind kind, HANDLE handle, ULONG *size)
{
	BYTE *whole, *at;
	switch (kind) {
	case DATA_BITMAP: {
		BITMAP shape = {0};
		GetObjectW(handle, sizeof shape, &shape);
		const ULONG bits = (ULONG)shape.bmWidthBytes * (ULONG)shape.bmHeight;
		at = whole = room_for(*size = 24 + bits);
		at = put_number(put_number(put_number(at, bits), (ULONG)shape.bmType), (ULONG)shape.bmWidth);
		at = put_number(put_number(at, (ULONG)shape.bmHeight), (ULONG)shape.bmWidthBytes);
		at = put_number(at, MAKELONG(shape.bmPlanes, shape.bmBitsPixel));
		GetBitmapBits(handle, (LONG)bits, at);
		return whole;
	}
	case DATA_PALETTE: {
		const UINT count = GetPaletteEntries(handle, 0, 0, NULL);
		at = whole = room_for(*size = 8 + count * sizeof(PALETTEENTRY));
		at = put_number(put_number(at, count), MAKELONG(0x300, count));
		GetPaletteEntries(handle, 0, count, (PALETTEENTRY *)at);
		return whole;
	}
	case DATA_METAFILE:
	case DATA_ENHANCED: {
		const ULONG bits = kind == DATA_METAFILE ? GetMetaFileBitsEx(handle, 0, NULL) : GetEnhMetaFileBits(handle, 0, NULL);
		at = whole = room_for(*size = 8 + bits);
		at = put_number(put_number(at, bits), bits);
		if (kind == DATA_METAFILE)
			GetMetaFileBitsEx(handle, bits, at);
		else
			GetEnhMetaFileBits(handle, bits, at);
		return whole;
	}
	case DATA_PICTURE: {
		const METAFILEPICT *locked = GlobalLock(handle);
		const METAFILEPICT picture = locked ? *locked : (METAFILEPICT){0};
		ULONG bits = 0;
		BYTE *file = picture.hMF ? data_of(DATA_METAFILE, picture.hMF, &bits) : NULL;
		if (locked)
			GlobalUnlock(handle);
		at = whole = room_for(*size = 16 + (file ? 8 + bits : 0));
		at = put_number(put_number(put_number(at, (ULONG)picture.mm), (ULONG)picture.xExt), (ULONG)picture.yExt);
		at = put_number(at, file ? POINTER_MARK : 0);
		if (file) {
			at = put_number(put_number(at, WDT_REMOTE_CALL), (ULONG)(ULONG_PTR)picture.hMF);
			CopyMemory(at, file, bits);
		}
		HeapFree(GetProcessHeap(), 0, file);
		return whole;
	}
	default: {
		const ULONG bytes = (ULONG)GlobalSize(handle);
		const void *memory = GlobalLock(handle);
		at = whole = room_for(*size = 12 + bytes);
		at = put_number(put_number(put_number(at, bytes), (ULONG)(ULONG_PTR)handle), bytes);
		if (memory) {
			CopyMemory(at, memory, bytes);
			GlobalUnlock(handle);
		}
		return whole;
	}
	}
}

/* The other way: makes the handle, and leaves the end of the data. */
static HANDLE data_from(data_kind kind, BYTE *at, BYTE **end)
{
	ULONG size, value;
	HANDLE made = NULL;
	at = get_number(at, &size);
	switch (kind) {
	case DATA_BITMAP: {
		ULONG shape[5];
		CopyMemory(shape, at, sizeof shape);
		at += sizeof shape;
		made = CreateBitmap((int)shape[1], (int)shape[2], LOWORD(shape[4]), HIWORD(shape[4]), NULL);
		if (made)
			SetBitmapBits(made, size, at);
		break;
	}
	case DATA_PALETTE:
		made = CreatePalette((const LOGPALETTE *)at);
		size = 4 + size * sizeof(PALETTEENTRY);
		break;
	case DATA_METAFILE:
	case DATA_ENHANCED:
		at = get_number(at, &size);
		made = kind == DATA_METAFILE ? (HANDLE)SetMetaFileBitsEx(size, at) : (HANDLE)SetEnhMetaFileBits(size, at);
		break;
	case DATA_PICTURE: {
		METAFILEPICT picture = {(LONG)size};
		at = get_number(at, &value);
		picture.xExt = (LONG)value;
		at = get_number(at, &value);
		picture.yExt = (LONG)value;
		at = get_number(at, &value);
		if (value) {
			at = get_number(get_number(at, &value), &size);
			if (value != WDT_REMOTE_CALL)
				RaiseException(RPC_S_INVALID_TAG, 0, 0, NULL);
			picture.hMF = data_from(DATA_METAFILE, at, &at);
		}
		size = 0;
		made = GlobalAlloc(GMEM_MOVEABLE, sizeof picture);
		METAFILEPICT *locked = made ? GlobalLock(made) : NULL;
		if (locked) {
			*locked = picture;
			GlobalUnlock(made);
		}
		break;
	}
	default: {
		at = get_number(get_number(at, &value), &size);
		made = GlobalAlloc(GMEM_MOVEABLE, size);
		void *memory = made ? GlobalLock(made) : NULL;
		if (memory) {
			CopyMemory(memory, at, size);
			GlobalUnlock(made);
		}
	}
	}
	*end = at + size;
	return made;
}

/* Within a process a handle to memory is written as wide as a pointer, and one of GDI in the 32 bits it has. */
static BOOL whole_pointer(data_kind kind)
{
	return sizeof(void *) == 8 && (kind == DATA_GLOBAL || kind == DATA_PICTURE);
}

static ULONG data_size(const ULONG *flags, ULONG start, data_kind kind, HANDLE handle)
{
	ULONG size = 0;
	if (within_process(flags))
		return whole_pointer(kind) ? aligned(aligned(start, 4) + 4, 8) + 8 : aligned(start, 4) + 8;
	if (handle)
		HeapFree(GetProcessHeap(), 0, data_of(kind, handle, &size));
	return aligned(start, 4) + 8 + size;
}

static BYTE *data_write(const ULONG *flags, BYTE *buffer, data_kind kind, HANDLE handle)
{
	BYTE *at = aligned_in(buffer, 4);
	ULONG size;
	if (within_process(flags) && whole_pointer(kind)) {
		at = aligned_in(put_number(at, WDT_INPROC64_CALL), sizeof handle);
		CopyMemory(at, &handle, sizeof handle);
		return at + sizeof handle;
	}
	at = put_number(put_number(at, within_process(flags) ? WDT_INPROC_CALL : WDT_REMOTE_CALL), (ULONG)(ULONG_PTR)handle);
	if (within_process(flags) || !handle)
		return at;
	BYTE *data = data_of(kind, handle, &size);
	CopyMemory(at, data, size);
	HeapFree(GetProcessHeap(), 0, data);
	return at + size;
}

static BYTE *data_read(BYTE *buffer, data_kind kind, HANDLE *handle)
{
	ULONG mark, value;
	BYTE *at = get_number(aligned_in(buffer, 4), &mark);
	*handle = NULL;
	if (mark == WDT_INPROC64_CALL && whole_pointer(kind)) {
		at = aligned_in(at, sizeof *handle);
		CopyMemory(handle, at, sizeof *handle);
		return at + sizeof *handle;
	}
	if (mark != WDT_REMOTE_CALL && mark != WDT_INPROC_CALL)
		RaiseException(RPC_S_INVALID_TAG, 0, 0, NULL);
	at = get_number(at, &value);
	if (mark == WDT_INPROC_CALL)
		*handle = (HANDLE)(LONG_PTR)(LONG)value;
	else if (value)
		*handle = data_from(kind, at, &at);
	return at;
}

static void data_free(const ULONG *flags, data_kind kind, HANDLE handle)
{
	static const DWORD media[] = {TYMED_HGLOBAL, TYMED_GDI, TYMED_GDI, TYMED_NULL, TYMED_MFPICT, TYMED_ENHMF};
	STGMEDIUM medium = {media[kind], {.hGlobal = handle}};
	if (within_process(flags) || !handle)
		return;
	if (kind == DATA_METAFILE)
		DeleteMetaFile(handle);
	else
		ReleaseStgMedium(&medium);
}

#define DATA_HANDLE(type, kind) \
	ULONG __RPC_USER type##_UserSize(ULONG *flags, ULONG start, type *handle) \
	{ \
		return data_size(flags, start, kind, *handle); \
	} \
	BYTE *__RPC_USER type##_UserMarshal(ULONG *flags, BYTE *buffer, type *handle) \
	{ \
		return data_write(flags, buffer, kind, *handle); \
	} \
	BYTE *__RPC_USER type##_UserUnmarshal(ULONG *flags, BYTE *buffer, type *handle) \
	{ \
		HANDLE value; \
		buffer = data_read(buffer, kind, &value); \
		*handle = value; \
		return buffer; \
	} \
	void __RPC_USER type##_UserFree(ULONG *flags, type *handle) \
	{ \
		data_free(flags, kind, *handle); \
	}

DATA_HANDLE(HGLOBAL, DATA_GLOBAL)
DATA_HANDLE(HBITMAP, DATA_BITMAP)
DATA_HANDLE(HPALETTE, DATA_PALETTE)
DATA_HANDLE(HMETAFILE, DATA_METAFILE)
DATA_HANDLE(HMETAFILEPICT, DATA_PICTURE)
DATA_HANDLE(HENHMETAFILE, DATA_ENHANCED)

/* --- Formats: a registered one goes to another process by its name, and its number does where no memory is shared. --- */

static ULONG format_name(CLIPFORMAT format, const ULONG *flags, WCHAR *name)
{
	const WORD context = LOWORD(*flags);
	return (context == MSHCTX_LOCAL || context == MSHCTX_DIFFERENTMACHINE) && format >= 0xc000 ? (ULONG)GetClipboardFormatNameW(format, name, 255) + 1 : 0;
}

/* The name is an array, which has its size, where it begins and its length before it. */
ULONG __RPC_USER CLIPFORMAT_UserSize(ULONG *flags, ULONG start, CLIPFORMAT *format)
{
	WCHAR name[256];
	const ULONG length = format_name(*format, flags, name);
	return aligned(start, 4) + 8 + (length ? 12 + length * sizeof(WCHAR) : 0);
}

BYTE *__RPC_USER CLIPFORMAT_UserMarshal(ULONG *flags, BYTE *buffer, CLIPFORMAT *format)
{
	WCHAR name[256];
	const ULONG length = format_name(*format, flags, name);
	BYTE *at = put_number(put_number(aligned_in(buffer, 4), length ? WDT_REMOTE_CALL : WDT_INPROC_CALL), *format);
	if (!length)
		return at;
	at = put_number(put_number(put_number(at, length), 0), length);
	CopyMemory(at, name, length * sizeof(WCHAR));
	return at + length * sizeof(WCHAR);
}

BYTE *__RPC_USER CLIPFORMAT_UserUnmarshal(ULONG *flags, BYTE *buffer, CLIPFORMAT *format)
{
	WCHAR name[256];
	ULONG mark, value, room, first, length;
	BYTE *at = get_number(get_number(aligned_in(buffer, 4), &mark), &value);
	if (mark == WDT_INPROC_CALL) {
		*format = (CLIPFORMAT)value;
		return at;
	}
	if (mark != WDT_REMOTE_CALL)
		RaiseException(RPC_S_INVALID_TAG, 0, 0, NULL);
	at = get_number(get_number(get_number(at, &room), &first), &length);
	if (first || !length || length != room || length > ARRAYSIZE(name))
		RaiseException(RPC_S_INVALID_BOUND, 0, 0, NULL);
	CopyMemory(name, at, length * sizeof(WCHAR));
	if (name[length - 1])
		RaiseException(RPC_S_INVALID_BOUND, 0, 0, NULL);
	*format = (CLIPFORMAT)RegisterClipboardFormatW(name);
	return at + length * sizeof(WCHAR);
}

void __RPC_USER CLIPFORMAT_UserFree(ULONG *flags, CLIPFORMAT *format)
{
}

/* --- Interfaces: the size of what the marshaller wrote, and that. --- */

ULONG __RPC_USER WdtpInterfacePointer_UserSize(ULONG *flags, ULONG context, ULONG start, IUnknown *object, REFIID iid)
{
	ULONG size = 0;
	if (object)
		CoGetMarshalSizeMax(&size, iid, object, LOWORD(context), NULL, MSHLFLAGS_NORMAL);
	return aligned(start, 4) + 4 + size;
}

BYTE *__RPC_USER WdtpInterfacePointer_UserMarshal(ULONG *flags, ULONG context, BYTE *buffer, IUnknown *object, REFIID iid)
{
	const LARGE_INTEGER start = {{0}};
	ULARGE_INTEGER end;
	ULONG size = 0;
	IStream *stream;
	BYTE *at = aligned_in(buffer, 4);
	if (object && SUCCEEDED(CreateStreamOnHGlobal(NULL, TRUE, &stream))) {
		const HRESULT result = CoMarshalInterface(stream, iid, object, LOWORD(context), NULL, MSHLFLAGS_NORMAL);
		if (SUCCEEDED(result)) {
			IStream_Seek(stream, start, STREAM_SEEK_CUR, &end);
			IStream_Seek(stream, start, STREAM_SEEK_SET, NULL);
			size = end.LowPart;
			raven_read(stream, at + 4, size);
		}
		IStream_Release(stream);
		if (FAILED(result))
			RaiseException(result, 0, 0, NULL);
	}
	return put_number(at, size) + size;
}

BYTE *__RPC_USER WdtpInterfacePointer_UserUnmarshal(ULONG *flags, BYTE *buffer, IUnknown **object, REFIID iid)
{
	const LARGE_INTEGER start = {{0}};
	IStream *stream;
	ULONG size;
	BYTE *at = get_number(aligned_in(buffer, 4), &size);
	*object = NULL;
	if (size && SUCCEEDED(CreateStreamOnHGlobal(NULL, TRUE, &stream))) {
		HRESULT result = raven_write(stream, at, size);
		IStream_Seek(stream, start, STREAM_SEEK_SET, NULL);
		if (SUCCEEDED(result))
			result = CoUnmarshalInterface(stream, iid, (void **)object);
		IStream_Release(stream);
		if (FAILED(result))
			RaiseException(result, 0, 0, NULL);
	}
	return at + size;
}

void __RPC_USER WdtpInterfacePointer_UserFree(IUnknown *object)
{
	if (object)
		IUnknown_Release(object);
}

/* --- Media: the kind, what it holds, and the object that releases it. --- */

static data_kind kind_of(DWORD medium)
{
	switch (medium) {
	case TYMED_GDI:
		return DATA_BITMAP;
	case TYMED_MFPICT:
		return DATA_PICTURE;
	case TYMED_ENHMF:
		return DATA_ENHANCED;
	default:
		return DATA_GLOBAL;
	}
}

static const IID *interface_of(DWORD medium)
{
	return medium == TYMED_ISTREAM ? &IID_IStream : medium == TYMED_ISTORAGE ? &IID_IStorage : NULL;
}

ULONG __RPC_USER STGMEDIUM_UserSize(ULONG *flags, ULONG start, STGMEDIUM *medium)
{
	ULONG at = aligned(start, 4) + 4;
	const IID *iid = interface_of(medium->tymed);
	if (iid)
		at = WdtpInterfacePointer_UserSize(flags, *flags, at, (IUnknown *)medium->pstm, iid);
	else if (medium->tymed == TYMED_FILE)
		at += 4 + (medium->lpszFileName ? (ULONG)(lstrlenW(medium->lpszFileName) + 1) * sizeof(WCHAR) : 0);
	else if (medium->tymed != TYMED_NULL)
		at = data_size(flags, at, kind_of(medium->tymed), medium->hGlobal);
	return WdtpInterfacePointer_UserSize(flags, *flags, at, medium->pUnkForRelease, &IID_IUnknown);
}

BYTE *__RPC_USER STGMEDIUM_UserMarshal(ULONG *flags, BYTE *buffer, STGMEDIUM *medium)
{
	BYTE *at = put_number(aligned_in(buffer, 4), medium->tymed);
	const IID *iid = interface_of(medium->tymed);
	if (iid) {
		at = WdtpInterfacePointer_UserMarshal(flags, *flags, at, (IUnknown *)medium->pstm, iid);
	} else if (medium->tymed == TYMED_FILE) {
		const ULONG size = medium->lpszFileName ? (ULONG)(lstrlenW(medium->lpszFileName) + 1) * sizeof(WCHAR) : 0;
		at = put_number(at, size);
		CopyMemory(at, medium->lpszFileName, size);
		at += size;
	} else if (medium->tymed != TYMED_NULL) {
		at = data_write(flags, at, kind_of(medium->tymed), medium->hGlobal);
	}
	return WdtpInterfacePointer_UserMarshal(flags, *flags, at, medium->pUnkForRelease, &IID_IUnknown);
}

BYTE *__RPC_USER STGMEDIUM_UserUnmarshal(ULONG *flags, BYTE *buffer, STGMEDIUM *medium)
{
	ULONG kind, size;
	BYTE *at = get_number(aligned_in(buffer, 4), &kind);
	const IID *iid = interface_of(kind);
	ZeroMemory(medium, sizeof *medium);
	medium->tymed = kind;
	if (iid) {
		at = WdtpInterfacePointer_UserUnmarshal(flags, at, (IUnknown **)&medium->pstm, iid);
	} else if (kind == TYMED_FILE) {
		at = get_number(at, &size);
		medium->lpszFileName = size ? CoTaskMemAlloc(size) : NULL;
		if (medium->lpszFileName)
			CopyMemory(medium->lpszFileName, at, size);
		at += size;
	} else if (kind != TYMED_NULL) {
		at = data_read(at, kind_of(kind), &medium->hGlobal);
	}
	return WdtpInterfacePointer_UserUnmarshal(flags, at, &medium->pUnkForRelease, &IID_IUnknown);
}

/* What came within the process still belongs to the caller, unless there is an object to release it. */
void __RPC_USER STGMEDIUM_UserFree(ULONG *flags, STGMEDIUM *medium)
{
	const BOOL handle = medium->tymed != TYMED_FILE && !interface_of(medium->tymed);
	if (medium->pUnkForRelease || !handle || !within_process(flags))
		ReleaseStgMedium(medium);
}

/* --- Lists of names, ended by a null pointer. --- */

static ULONG names_size(SNB names, ULONG *count)
{
	ULONG size = 0;
	*count = 0;
	for (; names && names[*count]; ++*count)
		size += (ULONG)(lstrlenW(names[*count]) + 1) * sizeof(WCHAR);
	return size;
}

ULONG __RPC_USER SNB_UserSize(ULONG *flags, ULONG start, SNB *names)
{
	ULONG count;
	return aligned(start, 4) + 8 + names_size(*names, &count);
}

BYTE *__RPC_USER SNB_UserMarshal(ULONG *flags, BYTE *buffer, SNB *names)
{
	ULONG count, index;
	const ULONG size = names_size(*names, &count);
	BYTE *at = put_number(put_number(aligned_in(buffer, 4), count), size);
	for (index = 0; index < count; ++index) {
		const ULONG bytes = (ULONG)(lstrlenW((*names)[index]) + 1) * sizeof(WCHAR);
		CopyMemory(at, (*names)[index], bytes);
		at += bytes;
	}
	return at;
}

/* The pointers and the names they point at are one block. */
BYTE *__RPC_USER SNB_UserUnmarshal(ULONG *flags, BYTE *buffer, SNB *names)
{
	ULONG count, size, index;
	BYTE *at = get_number(get_number(aligned_in(buffer, 4), &count), &size);
	*names = NULL;
	if (!count)
		return at;
	LPOLESTR *list = CoTaskMemAlloc((count + 1) * sizeof *list + size);
	if (!list)
		RaiseException(E_OUTOFMEMORY, 0, 0, NULL);
	WCHAR *text = (WCHAR *)(list + count + 1);
	CopyMemory(text, at, size);
	for (index = 0; index < count; ++index) {
		list[index] = text;
		text += lstrlenW(text) + 1;
	}
	list[count] = NULL;
	*names = list;
	return at + size;
}

void __RPC_USER SNB_UserFree(ULONG *flags, SNB *names)
{
	CoTaskMemFree(*names);
	*names = NULL;
}

/* --- Results. --- */

HRESULT WINAPI CoMarshalHresult(LPSTREAM stream, HRESULT value)
{
	return stream ? raven_write(stream, &value, sizeof value) : E_INVALIDARG;
}

HRESULT WINAPI CoUnmarshalHresult(LPSTREAM stream, HRESULT *value)
{
	return stream && value ? raven_read(stream, value, sizeof *value) : E_INVALIDARG;
}
