/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 *
 * What programs put on the clipboard and take from it. The host keeps the clipboard that all processes share, as bytes (desktop/clipboard_api.cpp);
 * here are the handles of this process: memory, and graphics objects made from their bytes and turned into them, and the formats that Windows
 * makes of others. */
#include "user32_private.h"

/* RavenClipboardFind's answer. */
struct found {
	UINT from, kind, serial_low, serial_high, size, owner_low, owner_high;
};

__declspec(dllimport) BOOL WINAPI RavenClipboardOpen(HWND window, BOOL *ours);
__declspec(dllimport) BOOL WINAPI RavenClipboardEmpty(void);
__declspec(dllimport) ULONG_PTR WINAPI RavenClipboardPut(UINT format, UINT kind, const void *bytes, UINT size, UINT from);
__declspec(dllimport) BOOL WINAPI RavenClipboardFind(UINT format, struct found *found);
__declspec(dllimport) BOOL WINAPI RavenClipboardRead(const ULONGLONG *serial, void *bytes, UINT size);
__declspec(dllimport) BOOL WINAPI RavenClipboardRendering(BOOL begins);
__declspec(dllimport) BOOL WINAPI RavenClipboardHold(HANDLE object, BOOL held);

enum { KIND_MEMORY, KIND_BITMAP, KIND_PALETTE, KIND_ENHANCED, KIND_PICTURE };

/* A handle this process has for the bytes of a format. */
struct kept {
	struct kept *next;
	UINT format, kind;
	ULONGLONG serial;
	HANDLE handle;
};

/* The bytes of a METAFILEPICT: its three numbers, the same in programs of either width, and then the metafile's own. */
struct picture_header {
	LONG mode, width, height;
};

static struct kept *every_kept;
static SRWLOCK kept_lock = SRWLOCK_INIT;

static void *take(SIZE_T size) { return HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, size ? size : 1); }

static void drop(void *block)
{
	if (block)
		HeapFree(GetProcessHeap(), 0, block);
}

static UINT kind_of(UINT format)
{
	switch (format) {
	case CF_BITMAP: case CF_DSPBITMAP: return KIND_BITMAP;
	case CF_PALETTE: return KIND_PALETTE;
	case CF_ENHMETAFILE: case CF_DSPENHMETAFILE: return KIND_ENHANCED;
	case CF_METAFILEPICT: case CF_DSPMETAFILEPICT: return KIND_PICTURE;
	}
	return KIND_MEMORY;
}

/* ---- the handles of this process ---- */

static void free_handle(UINT kind, HANDLE handle)
{
	switch (kind) {
	case KIND_BITMAP: case KIND_PALETTE:
		RavenClipboardHold(handle, FALSE);
		DeleteObject(handle);
		return;
	case KIND_ENHANCED:
		DeleteEnhMetaFile(handle);
		return;
	case KIND_PICTURE: {
		const METAFILEPICT *const picture = GlobalLock(handle);
		if (picture) {
			DeleteMetaFile(picture->hMF);
			GlobalUnlock(handle);
		}
		break;
	}
	}
	GlobalFree(handle);
}

/* Remembers a handle for a format in place of the one there was, which is freed; without a handle only that. */
static void keep(UINT format, UINT kind, ULONGLONG serial, HANDLE handle)
{
	struct kept **at, *old;
	struct kept *const entry = handle ? take(sizeof(*entry)) : NULL;
	AcquireSRWLockExclusive(&kept_lock);
	for (at = &every_kept; *at && (*at)->format != format; at = &(*at)->next)
		;
	if ((old = *at))
		*at = old->next;
	if (entry) {
		entry->next = every_kept;
		entry->format = format;
		entry->kind = kind;
		entry->serial = serial;
		entry->handle = handle;
		every_kept = entry;
	}
	ReleaseSRWLockExclusive(&kept_lock);
	/* What lies there is not the program's to delete any more. */
	if (entry && (kind == KIND_BITMAP || kind == KIND_PALETTE))
		RavenClipboardHold(handle, TRUE);
	if (!old)
		return;
	if (old->handle != handle)
		free_handle(old->kind, old->handle);
	drop(old);
}

/* Frees what is remembered: all of it, or only what lies in memory. */
static void forget(BOOL graphics)
{
	struct kept **at = &every_kept, *gone = NULL;
	AcquireSRWLockExclusive(&kept_lock);
	while (*at) {
		struct kept *const entry = *at;
		if (!graphics && entry->kind != KIND_MEMORY && entry->kind != KIND_PICTURE) {
			at = &entry->next;
			continue;
		}
		*at = entry->next;
		entry->next = gone;
		gone = entry;
	}
	ReleaseSRWLockExclusive(&kept_lock);
	while (gone) {
		struct kept *const entry = gone;
		gone = entry->next;
		free_handle(entry->kind, entry->handle);
		drop(entry);
	}
}

static HANDLE remembered(UINT format, ULONGLONG serial)
{
	const struct kept *entry;
	HANDLE handle = NULL;
	UINT kind = 0;
	AcquireSRWLockShared(&kept_lock);
	for (entry = every_kept; entry; entry = entry->next)
		if (entry->format == format && entry->serial == serial) {
			handle = entry->handle;
			kind = entry->kind;
		}
	ReleaseSRWLockShared(&kept_lock);
	/* A program may delete the bitmap or the palette it gave away, which is then made again. */
	return (kind == KIND_BITMAP || kind == KIND_PALETTE) && !GetObjectType(handle) ? NULL : handle;
}

/* ---- pictures in memory ---- */

static UINT colours_of(const BITMAPINFOHEADER *header)
{
	return header->biBitCount > 8 ? header->biClrUsed : header->biClrUsed ? header->biClrUsed : 1u << header->biBitCount;
}

/* Where the pixels begin, after the masks that follow a short header and the colours; 0 when the picture is not whole. */
static UINT pixels_at(const BYTE *dib, UINT size)
{
	const BITMAPINFOHEADER *const header = (const BITMAPINFOHEADER *)dib;
	ULONGLONG at, pixels;
	if (size < sizeof(*header) || header->biSize < sizeof(*header) || header->biSize > size || header->biWidth <= 0 || !header->biHeight || colours_of(header) > 65536)
		return 0;
	at = header->biSize + (header->biSize == sizeof(*header) && header->biCompression == BI_BITFIELDS ? 12 : 0) + colours_of(header) * sizeof(RGBQUAD);
	pixels = (ULONGLONG)((ULONGLONG)header->biWidth * header->biBitCount + 31) / 32 * 4 * (header->biHeight < 0 ? -(LONGLONG)header->biHeight : header->biHeight);
	if (header->biCompression != BI_RGB && header->biCompression != BI_BITFIELDS)
		pixels = header->biSizeImage;
	return at + pixels <= size ? (UINT)at : 0;
}
