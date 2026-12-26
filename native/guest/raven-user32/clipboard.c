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
