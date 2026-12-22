/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 *
 * Metafiles as programs make, copy and keep them in files. The runtime records them and holds their bytes; playing them is in play_emf.c
 * and play_wmf.c.
 */
#include "metafile.h"

__declspec(dllimport) HDC WINAPI RavenMetafileCreate(BOOL enhanced, HDC reference, const RECT *frame, const WCHAR *description, WCHAR *file);
__declspec(dllimport) HGDIOBJ WINAPI RavenMetafileClose(HDC dc, BOOL enhanced, WCHAR **file);

void *gdi_allocate(SIZE_T size)
{
	void *memory = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, size ? size : 1);
	if (!memory)
		SetLastError(ERROR_NOT_ENOUGH_MEMORY);
	return memory;
}

void gdi_free(void *memory)
{
	if (memory)
		HeapFree(GetProcessHeap(), 0, memory);
}

static WCHAR *copy_text(const WCHAR *text)
{
	WCHAR *copy = gdi_allocate((lstrlenW(text) + 1) * sizeof(WCHAR));
	return copy ? lstrcpyW(copy, text) : NULL;
}

static WCHAR *widen(const char *text, int length)
{
	int count = MultiByteToWideChar(CP_ACP, 0, text, length, NULL, 0);
	WCHAR *wide = gdi_allocate((count + 1) * sizeof(WCHAR));
	if (wide)
		MultiByteToWideChar(CP_ACP, 0, text, length, wide, count);
	return wide;
}

BYTE *metafile_bytes(HGDIOBJ file, BOOL enhanced, UINT *size)
{
	*size = enhanced ? GetEnhMetaFileBits(file, 0, NULL) : GetMetaFileBitsEx(file, 0, NULL);
	BYTE *bytes = *size ? gdi_allocate(*size) : NULL;
	if (bytes)
		enhanced ? GetEnhMetaFileBits(file, *size, bytes) : GetMetaFileBitsEx(file, *size, bytes);
	return bytes;
}

static HDC create(BOOL enhanced, HDC reference, const WCHAR *file, const RECT *frame, const WCHAR *description)
{
	WCHAR *name = NULL;
	if (file) {
		/* A file that cannot be made fails here, not when the picture is done. */
		HANDLE handle = CreateFileW(file, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
		if (handle == INVALID_HANDLE_VALUE)
			return NULL;
		CloseHandle(handle);
		name = copy_text(file);
		if (!name)
			return NULL;
	}
	HDC dc = RavenMetafileCreate(enhanced, reference, frame, description, name);
	if (!dc)
		gdi_free(name);
	return dc;
}

static BOOL write_file(HGDIOBJ metafile, BOOL enhanced, const WCHAR *name)
{
	UINT size;
	DWORD written = 0;
	BYTE *bytes = metafile_bytes(metafile, enhanced, &size);
	if (!bytes)
		return FALSE;
	HANDLE handle = CreateFileW(name, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
	BOOL done = handle != INVALID_HANDLE_VALUE && WriteFile(handle, bytes, size, &written, NULL) && written == size;
	if (handle != INVALID_HANDLE_VALUE)
		CloseHandle(handle);
	gdi_free(bytes);
	return done;
}

static HGDIOBJ read_file(const WCHAR *name, BOOL enhanced)
{
	HGDIOBJ metafile = NULL;
	HANDLE handle = name ? CreateFileW(name, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL) : INVALID_HANDLE_VALUE;
	if (handle == INVALID_HANDLE_VALUE)
		return NULL;
	DWORD size = GetFileSize(handle, NULL), read = 0;
	BYTE *bytes = size && size != INVALID_FILE_SIZE ? gdi_allocate(size) : NULL;
	if (bytes && ReadFile(handle, bytes, size, &read, NULL) && read == size)
		metafile = enhanced ? (HGDIOBJ)SetEnhMetaFileBits(size, bytes) : (HGDIOBJ)SetMetaFileBitsEx(size, bytes);
	gdi_free(bytes);
	CloseHandle(handle);
	return metafile;
}

static HGDIOBJ finish(HDC dc, BOOL enhanced)
{
	WCHAR *name = NULL;
	HGDIOBJ metafile = RavenMetafileClose(dc, enhanced, &name);
	if (metafile && name)
		write_file(metafile, enhanced, name);
	gdi_free(name);
	return metafile;
}

/* A copy in memory, or one that is also in a file. */
static HGDIOBJ copy(HGDIOBJ metafile, BOOL enhanced, const WCHAR *file)
{
	UINT size;
	if (file && !write_file(metafile, enhanced, file))
		return NULL;
	BYTE *bytes = metafile_bytes(metafile, enhanced, &size);
	HGDIOBJ made = !bytes ? NULL : enhanced ? (HGDIOBJ)SetEnhMetaFileBits(size, bytes) : (HGDIOBJ)SetMetaFileBitsEx(size, bytes);
	gdi_free(bytes);
	return made;
}

HDC WINAPI CreateEnhMetaFileW(HDC reference, LPCWSTR file, const RECT *frame, LPCWSTR description)
{
	return create(TRUE, reference, file, frame, description);
}

HDC WINAPI CreateEnhMetaFileA(HDC reference, LPCSTR file, const RECT *frame, LPCSTR description)
{
	WCHAR *name = file ? widen(file, -1) : NULL, *text = NULL;
	if (description) {
		/* The names of the program and of the picture, each with its zero. */
		int length = lstrlenA(description) + 1;
		text = widen(description, length + lstrlenA(description + length) + 1);
	}
	HDC dc = (!file || name) && (!description || text) ? create(TRUE, reference, name, frame, text) : NULL;
	gdi_free(text);
	gdi_free(name);
	return dc;
}

HDC WINAPI CreateMetaFileW(LPCWSTR file) { return create(FALSE, NULL, file, NULL, NULL); }

HDC WINAPI CreateMetaFileA(LPCSTR file)
{
	WCHAR *name = file ? widen(file, -1) : NULL;
	HDC dc = !file || name ? create(FALSE, NULL, name, NULL, NULL) : NULL;
	gdi_free(name);
	return dc;
}

HENHMETAFILE WINAPI CloseEnhMetaFile(HDC dc) { return finish(dc, TRUE); }
HMETAFILE WINAPI CloseMetaFile(HDC dc) { return finish(dc, FALSE); }

HENHMETAFILE WINAPI GetEnhMetaFileW(LPCWSTR file) { return read_file(file, TRUE); }
HMETAFILE WINAPI GetMetaFileW(LPCWSTR file) { return read_file(file, FALSE); }

HENHMETAFILE WINAPI GetEnhMetaFileA(LPCSTR file)
{
	WCHAR *name = file ? widen(file, -1) : NULL;
	HGDIOBJ metafile = read_file(name, TRUE);
	gdi_free(name);
	return metafile;
}

HMETAFILE WINAPI GetMetaFileA(LPCSTR file)
{
	WCHAR *name = file ? widen(file, -1) : NULL;
	HGDIOBJ metafile = read_file(name, FALSE);
	gdi_free(name);
	return metafile;
}

HENHMETAFILE WINAPI CopyEnhMetaFileW(HENHMETAFILE metafile, LPCWSTR file) { return copy(metafile, TRUE, file); }
HMETAFILE WINAPI CopyMetaFileW(HMETAFILE metafile, LPCWSTR file) { return copy(metafile, FALSE, file); }

HENHMETAFILE WINAPI CopyEnhMetaFileA(HENHMETAFILE metafile, LPCSTR file)
{
	WCHAR *name = file ? widen(file, -1) : NULL;
	HGDIOBJ made = !file || name ? copy(metafile, TRUE, name) : NULL;
	gdi_free(name);
	return made;
}

HMETAFILE WINAPI CopyMetaFileA(HMETAFILE metafile, LPCSTR file)
{
	WCHAR *name = file ? widen(file, -1) : NULL;
	HGDIOBJ made = !file || name ? copy(metafile, FALSE, name) : NULL;
	gdi_free(name);
	return made;
}

UINT bitmap_header_size(const BITMAPINFO *info, UINT usage)
{
	if (info->bmiHeader.biSize == sizeof(BITMAPCOREHEADER)) {
		const BITMAPCOREHEADER *core = (const BITMAPCOREHEADER *)info;
		return sizeof(*core) + (core->bcBitCount <= 8 ? (1 << core->bcBitCount) * (usage == DIB_PAL_COLORS ? 2 : 3) : 0);
	}
	UINT colors = info->bmiHeader.biClrUsed;
	if (info->bmiHeader.biBitCount && info->bmiHeader.biBitCount <= 8 && (!colors || colors > 1u << info->bmiHeader.biBitCount))
		colors = 1u << info->bmiHeader.biBitCount;
	if (colors > 256)
		colors = 256;
	UINT masks = info->bmiHeader.biCompression == BI_BITFIELDS && info->bmiHeader.biSize == sizeof(BITMAPINFOHEADER) ? 12 : 0;
	return info->bmiHeader.biSize + masks + colors * (usage == DIB_PAL_COLORS ? 2 : 4);
}

BOOL open_image(record_image *image, const BITMAPINFO *info, const void *bits, UINT usage)
{
	BOOL core = info->bmiHeader.biSize == sizeof(BITMAPCOREHEADER);
	int width = core ? ((const BITMAPCOREHEADER *)info)->bcWidth : info->bmiHeader.biWidth;
	int height = core ? ((const BITMAPCOREHEADER *)info)->bcHeight : info->bmiHeader.biHeight;
	BITMAPINFO format = {{sizeof(BITMAPINFOHEADER), width, height, 1, 32, BI_RGB}};
	void *pixels = NULL;
	image->width = width;
	image->height = height < 0 ? -height : height;
	image->dc = CreateCompatibleDC(NULL);
	image->bitmap = CreateDIBSection(NULL, &format, DIB_RGB_COLORS, &pixels, NULL, 0);
	if (!image->dc || !image->bitmap) {
		image->previous = NULL;
		close_image(image);
		return FALSE;
	}
	/* Pixels of 32 bits keep their alpha. */
	if (!core && info->bmiHeader.biBitCount == 32 && info->bmiHeader.biCompression == BI_RGB)
		CopyMemory(pixels, bits, (SIZE_T)width * image->height * 4);
	else
		SetDIBits(image->dc, image->bitmap, 0, image->height, bits, info, usage);
	image->previous = SelectObject(image->dc, image->bitmap);
	return TRUE;
}

void close_image(record_image *image)
{
	if (image->previous)
		SelectObject(image->dc, image->previous);
	if (image->bitmap)
		DeleteObject(image->bitmap);
	if (image->dc)
		DeleteDC(image->dc);
}
