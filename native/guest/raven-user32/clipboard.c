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

static void *bitmap_bytes(HBITMAP bitmap, UINT *size)
{
	BITMAP shape;
	BITMAPINFOHEADER *header;
	UINT depth, stride, colours;
	HDC screen;
	BOOL whole;
	if (GetObjectW(bitmap, sizeof(shape), &shape) != sizeof(shape) || shape.bmWidth <= 0 || shape.bmHeight <= 0)
		return NULL;
	depth = shape.bmBitsPixel == 16 ? 24 : shape.bmBitsPixel;
	colours = depth <= 8 ? 1u << depth : 0;
	stride = (UINT)(((ULONGLONG)shape.bmWidth * depth + 31) / 32 * 4);
	*size = sizeof(*header) + colours * sizeof(RGBQUAD) + stride * shape.bmHeight;
	if (!(header = take(*size)))
		return NULL;
	header->biSize = sizeof(*header);
	header->biWidth = shape.bmWidth;
	header->biHeight = shape.bmHeight;
	header->biPlanes = 1;
	header->biBitCount = (WORD)depth;
	header->biSizeImage = stride * shape.bmHeight;
	screen = GetDC(NULL);
	whole = GetDIBits(screen, bitmap, 0, shape.bmHeight, (BYTE *)(header + 1) + colours * sizeof(RGBQUAD), (BITMAPINFO *)header, DIB_RGB_COLORS) != 0;
	ReleaseDC(NULL, screen);
	if (whole)
		return header;
	drop(header);
	return NULL;
}

static HBITMAP bitmap_from(const BYTE *dib, UINT size)
{
	const BITMAPINFOHEADER *const header = (const BITMAPINFOHEADER *)dib;
	const UINT at = pixels_at(dib, size);
	HBITMAP bitmap;
	HDC screen;
	/* Windows makes no bitmap of a picture whose lines go downwards. */
	if (!at || header->biHeight < 0) {
		SetLastError(ERROR_INVALID_PARAMETER);
		return NULL;
	}
	screen = GetDC(NULL);
	if (header->biBitCount == 1) {
		bitmap = CreateBitmap(header->biWidth, header->biHeight, 1, 1, NULL);
		if (bitmap)
			SetDIBits(screen, bitmap, 0, header->biHeight, dib + at, (const BITMAPINFO *)dib, DIB_RGB_COLORS);
	}
	else
		bitmap = CreateDIBitmap(screen, header, CBM_INIT, dib + at, (const BITMAPINFO *)dib, DIB_RGB_COLORS);
	ReleaseDC(NULL, screen);
	return bitmap;
}

/* The same picture with the header of the other length. */
static void *with_header(const BYTE *dib, UINT size, BOOL fifth, UINT *made_size)
{
	const BITMAPINFOHEADER *const header = (const BITMAPINFOHEADER *)dib;
	const UINT at = pixels_at(dib, size);
	UINT colours, masks_from = 0, masks_to = 0, length = fifth ? sizeof(BITMAPV5HEADER) : sizeof(BITMAPINFOHEADER);
	DWORD masks[4] = {0};
	BITMAPV5HEADER *made;
	if (!at)
		return NULL;
	colours = colours_of(header) * sizeof(RGBQUAD);
	if (header->biCompression == BI_BITFIELDS) {
		masks_from = header->biSize >= sizeof(BITMAPV4HEADER) ? 16 : 12;
		CopyMemory(masks, dib + sizeof(BITMAPINFOHEADER), masks_from);
	}
	if (!fifth && header->biCompression == BI_BITFIELDS)
		masks_to = 12;
	*made_size = length + masks_to + colours + (size - at);
	if (!(made = take(*made_size)))
		return NULL;
	CopyMemory(made, header, sizeof(*header));
	made->bV5Size = length;
	if (fifth) {
		if (header->biCompression == BI_BITFIELDS)
			CopyMemory(&made->bV5RedMask, masks, sizeof(masks));
		made->bV5CSType = LCS_sRGB;
		made->bV5Intent = LCS_GM_IMAGES;
	}
	else
		CopyMemory((BYTE *)made + length, masks, masks_to);
	CopyMemory((BYTE *)made + length + masks_to, dib + at - colours, colours + (size - at));
	return made;
}

/* ---- handles as bytes, and back ---- */

/* The bytes of what a program puts on the clipboard. Text always ends with a zero there, whatever its last character was. */
static void *bytes_of(UINT format, HANDLE handle, UINT *size)
{
	BYTE *bytes = NULL;
	switch (kind_of(format)) {
	case KIND_BITMAP: return bitmap_bytes(handle, size);
	case KIND_PALETTE: {
		const UINT count = GetPaletteEntries(handle, 0, 0, NULL);
		LOGPALETTE *palette;
		*size = FIELD_OFFSET(LOGPALETTE, palPalEntry) + count * sizeof(PALETTEENTRY);
		if (!count || !(palette = take(*size)))
			return NULL;
		palette->palVersion = 0x300;
		palette->palNumEntries = (WORD)count;
		GetPaletteEntries(handle, 0, count, palette->palPalEntry);
		return palette;
	}
	case KIND_ENHANCED:
		*size = GetEnhMetaFileBits(handle, 0, NULL);
		if (*size && (bytes = take(*size)))
			GetEnhMetaFileBits(handle, *size, bytes);
		return bytes;
	case KIND_PICTURE: {
		const METAFILEPICT *const picture = GlobalLock(handle);
		struct picture_header *header;
		UINT length;
		if (!picture)
			return NULL;
		length = GetMetaFileBitsEx(picture->hMF, 0, NULL);
		*size = sizeof(*header) + length;
		if (length && (bytes = take(*size))) {
			header = (struct picture_header *)bytes;
			header->mode = picture->mm;
			header->width = picture->xExt;
			header->height = picture->yExt;
			GetMetaFileBitsEx(picture->hMF, length, header + 1);
		}
		GlobalUnlock(handle);
		return bytes;
	}
	}
	{
		BYTE *const memory = GlobalLock(handle);
		*size = (UINT)GlobalSize(handle);
		if (!memory)
			return NULL;
		if (format == CF_UNICODETEXT) {
			if (*size >= sizeof(WCHAR))
				ZeroMemory(memory + *size - sizeof(WCHAR), sizeof(WCHAR));
			else if (*size) {
				GlobalUnlock(handle);
				SetLastError(ERROR_INVALID_PARAMETER);
				return NULL;
			}
		}
		else if ((format == CF_TEXT || format == CF_OEMTEXT) && *size)
			memory[*size - 1] = 0;
		if ((bytes = take(*size)))
			CopyMemory(bytes, memory, *size);
		if (!*size)
			*size = format == CF_UNICODETEXT ? sizeof(WCHAR) : 1;
		GlobalUnlock(handle);
	}
	return bytes;
}

static HANDLE handle_from(UINT kind, BYTE *bytes, UINT size)
{
	HANDLE handle = NULL;
	switch (kind) {
	case KIND_BITMAP: return bitmap_from(bytes, size);
	case KIND_PALETTE: return CreatePalette((const LOGPALETTE *)bytes);
	case KIND_ENHANCED: return SetEnhMetaFileBits(size, bytes);
	case KIND_PICTURE: {
		const struct picture_header *const header = (const struct picture_header *)bytes;
		METAFILEPICT *const picture = GlobalAlloc(GMEM_FIXED, sizeof(*picture));
		if (!picture)
			return NULL;
		picture->mm = header->mode;
		picture->xExt = header->width;
		picture->yExt = header->height;
		picture->hMF = SetMetaFileBitsEx(size - sizeof(*header), (const BYTE *)(header + 1));
		return picture;
	}
	}
	if ((handle = GlobalAlloc(GMEM_FIXED, size)))
		CopyMemory(handle, bytes, size);
	return handle;
}

/* ---- the formats made from others ---- */

static UINT code_page_of(UINT format)
{
	UINT page = 0;
	const LCID *const locale = GetClipboardData(CF_LOCALE);
	if (format == CF_UNICODETEXT)
		return 0;
	if (locale)
		GetLocaleInfoW(*locale, (format == CF_TEXT ? LOCALE_IDEFAULTANSICODEPAGE : LOCALE_IDEFAULTCODEPAGE) | LOCALE_RETURN_NUMBER, (WCHAR *)&page, sizeof(page) / sizeof(WCHAR));
	return page ? page : format == CF_TEXT ? CP_ACP : CP_OEMCP;
}

/* Text of one code page as another ends at its first zero, and zeros fill the size it had. */
static void *narrow_as(UINT from, const BYTE *text, UINT size, UINT format, UINT *made_size)
{
	const UINT page_from = code_page_of(from), page_to = code_page_of(format);
	const int length = MultiByteToWideChar(page_from, 0, (const char *)text, -1, NULL, 0);
	WCHAR *const wide = length ? take(length * sizeof(WCHAR)) : NULL;
	BYTE *made = NULL;
	if (!wide)
		return NULL;
	MultiByteToWideChar(page_from, 0, (const char *)text, -1, wide, length);
	*made_size = WideCharToMultiByte(page_to, 0, wide, length, NULL, 0, NULL, NULL);
	if (*made_size < size)
		*made_size = size;
	if ((made = take(*made_size)))
		WideCharToMultiByte(page_to, 0, wide, length, (char *)made, *made_size, NULL, NULL);
	drop(wide);
	return made;
}

/* Text of one kind as another: every character of the memory, those behind the first zero too. */
static void *text_as(UINT from, const BYTE *text, UINT size, UINT format, UINT *made_size)
{
	const UINT page_from = code_page_of(from), page_to = code_page_of(format);
	WCHAR *wide = (WCHAR *)text;
	int length = size / sizeof(WCHAR);
	BYTE *made;
	if (from != CF_UNICODETEXT && format != CF_UNICODETEXT)
		return narrow_as(from, text, size, format, made_size);
	if (from == CF_OEMTEXT) {
		/* Its wide form is that of the text for windows made of it. */
		UINT between = 0;
		if (!(made = narrow_as(from, text, size, CF_TEXT, &between)))
			return NULL;
		wide = text_as(CF_TEXT, made, between, format, made_size);
		drop(made);
		return wide;
	}
	if (from != CF_UNICODETEXT) {
		length = MultiByteToWideChar(page_from, 0, (const char *)text, size, NULL, 0);
		if (!length || !(wide = take(length * sizeof(WCHAR))))
			return NULL;
		MultiByteToWideChar(page_from, 0, (const char *)text, size, wide, length);
	}
	if (format == CF_UNICODETEXT) {
		*made_size = length * sizeof(WCHAR);
		return wide;
	}
	*made_size = WideCharToMultiByte(page_to, 0, wide, length, NULL, 0, NULL, NULL);
	made = *made_size ? take(*made_size) : NULL;
	if (made)
		WideCharToMultiByte(page_to, 0, wide, length, (char *)made, *made_size, NULL, NULL);
	if (wide != (const WCHAR *)text)
		drop(wide);
	return made;
}

static void *enhanced_as_picture(HENHMETAFILE metafile, UINT *size)
{
	ENHMETAHEADER frame;
	struct picture_header *header = NULL;
	const HDC screen = GetDC(NULL);
	const UINT length = GetWinMetaFileBits(metafile, 0, NULL, MM_ANISOTROPIC, screen);
	if (length && GetEnhMetaFileHeader(metafile, sizeof(frame), &frame) && (header = take(sizeof(*header) + length))) {
		header->mode = MM_ANISOTROPIC;
		header->width = frame.rclFrame.right - frame.rclFrame.left;
		header->height = frame.rclFrame.bottom - frame.rclFrame.top;
		GetWinMetaFileBits(metafile, length, (BYTE *)(header + 1), MM_ANISOTROPIC, screen);
		*size = sizeof(*header) + length;
	}
	ReleaseDC(NULL, screen);
	return header;
}

static void *picture_as_enhanced(const BYTE *bytes, UINT size, UINT *made_size)
{
	const struct picture_header *const header = (const struct picture_header *)bytes;
	const METAFILEPICT picture = {header->mode, header->width, header->height, NULL};
	const HENHMETAFILE metafile = SetWinMetaFileBits(size - sizeof(*header), (const BYTE *)(header + 1), NULL, &picture);
	void *made = NULL;
	if (metafile) {
		made = bytes_of(CF_ENHMETAFILE, metafile, made_size);
		DeleteEnhMetaFile(metafile);
	}
	return made;
}

static void *picture_from_dib(const BYTE *dib, UINT size, UINT *made_size)
{
	const HBITMAP bitmap = bitmap_from(dib, size);
	void *const made = bitmap ? bitmap_bytes(bitmap, made_size) : NULL;
	if (bitmap)
		DeleteObject(bitmap);
	return made;
}

/* The bytes of a format made from those of another, which `source` is the handle of. */
static void *made_from(UINT from, HANDLE source, UINT format, UINT *size)
{
	UINT length = 0;
	BYTE *const bytes = bytes_of(from, source, &length);
	void *made = NULL;
	if (!bytes)
		return NULL;
	switch (format) {
	case CF_TEXT: case CF_OEMTEXT: case CF_UNICODETEXT:
		/* Whatever its last character was, text that is made ends with a zero. */
		if ((made = text_as(from, bytes, length, format, size))) {
			const UINT unit = format == CF_UNICODETEXT ? sizeof(WCHAR) : 1;
			if (*size >= unit)
				ZeroMemory((BYTE *)made + *size - unit, unit);
		}
		break;
	case CF_METAFILEPICT:
		made = enhanced_as_picture(source, size);
		break;
	case CF_ENHMETAFILE:
		made = picture_as_enhanced(bytes, length, size);
		break;
	case CF_BITMAP:
		made = picture_from_dib(bytes, length, size);
		break;
	case CF_DIB: case CF_DIBV5:
		/* A bitmap's bytes are a picture with the short header already. */
		made = with_header(bytes, length, format == CF_DIBV5, size);
		break;
	}
	drop(bytes);
	return made;
}

/* ---- what programs call ---- */

BOOL WINAPI OpenClipboard(HWND window)
{
	BOOL ours = FALSE;
	if (!RavenClipboardOpen(window, &ours))
		return FALSE;
	/* What another program has put there meanwhile, or this one without a window, is asked for anew. */
	if (!ours)
		forget(FALSE);
	return TRUE;
}

BOOL WINAPI EmptyClipboard(void)
{
	if (!RavenClipboardEmpty())
		return FALSE;
	forget(TRUE);
	return TRUE;
}

HANDLE WINAPI SetClipboardData(UINT format, HANDLE handle)
{
	const UINT kind = kind_of(format);
	struct found found;
	ULONGLONG serial;
	UINT size = 0;
	const DWORD error = GetLastError();
	void *bytes = NULL;
	if (handle && !(bytes = bytes_of(format, handle, &size)))
		return NULL;
	serial = RavenClipboardPut(format, kind, bytes, size, 0);
	drop(bytes);
	if (!serial)
		return NULL;
	/* The number a program of 32 bits is told is the lower half, so the whole one is asked for when the clipboard is this thread's.
	   Neither that nor success changes the last error. */
	if (handle && RavenClipboardFind(format, &found))
		serial = (ULONGLONG)found.serial_high << 32 | found.serial_low;
	keep(format, kind, serial, handle);
	SetLastError(error);
	return handle;
}

HANDLE WINAPI GetClipboardData(UINT format)
{
	struct found found;
	ULONGLONG serial;
	HANDLE handle;
	BYTE *bytes;
	if (!RavenClipboardFind(format, &found))
		return NULL;
	if (!found.serial_low && !found.serial_high) {
		if (found.from) {
			const UINT from = found.from;
			const HANDLE source = GetClipboardData(from);
			UINT size = 0;
			if (!source)
				return NULL;
			/* An owner that rendered the source may have put this format there as well. */
			if (!RavenClipboardFind(format, &found))
				return NULL;
			if (!found.serial_low && !found.serial_high) {
				if (!(bytes = made_from(from, source, format, &size)))
					return NULL;
				RavenClipboardPut(format, kind_of(format), bytes, size, from);
				drop(bytes);
			}
		}
		else {
			const HWND owner = (HWND)(ULONG_PTR)((ULONGLONG)found.owner_high << 32 | found.owner_low);
			if (!owner)
				return NULL;
			RavenClipboardRendering(TRUE);
			SendMessageW(owner, WM_RENDERFORMAT, format, 0);
			RavenClipboardRendering(FALSE);
			SetLastError(ERROR_SUCCESS);
		}
		if (!RavenClipboardFind(format, &found) || (!found.serial_low && !found.serial_high))
			return NULL;
	}
	serial = (ULONGLONG)found.serial_high << 32 | found.serial_low;
	if ((handle = remembered(format, serial)))
		return handle;
	if (!(bytes = take(found.size)))
		return NULL;
	if (RavenClipboardRead(&serial, bytes, found.size) && (handle = handle_from(found.kind, bytes, found.size)))
		keep(format, found.kind, serial, handle);
	drop(bytes);
	return handle;
}
