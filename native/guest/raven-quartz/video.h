/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven quartz component: what the parts of the video renderers share. */
#pragma once

#include "quartz.h"
#include <d3d9.h>
#include <vmr9.h>

typedef struct {
	filter filter;
	IVideoWindow window;
	IBasicVideo2 basic;
	IVMRWindowlessControl plain;
	IVMRWindowlessControl9 plain9;
	IVMRFilterConfig config;
	IVMRFilterConfig9 config9;
	IAMFilterMiscFlags flags;
	IUnknown *seeking;
	/* Held for the picture, its places and what the window looks like. */
	CRITICAL_SECTION lock;
	/* The picture shown last, top line first and with 32 bits a pixel. */
	DWORD *image;
	SIZE_T room;
	LONG width, height;
	BOOL drawn;
	/* Empty while the whole picture goes over the whole window. */
	RECT source, target;
	pacer pace;
	DWORD last_shown;
	/* How the pictures are shown, a VMR9Mode, and the window of the program that a windowless renderer draws in. */
	DWORD mode, streams, preferences, aspect;
	HWND clip;
	/* The renderer's own window, on a thread of its own. */
	HWND own;
	HANDLE thread, made;
	HWND owner, drain;
	COLORREF border;
	BOOL auto_show, cursor_hidden, full_screen;
	RECT restored;
	LONG_PTR restored_style;
} shower;

/* ---- the picture ---- */

BOOL shows(const AM_MEDIA_TYPE *type);
HRESULT keep_picture(shower *self, const AM_MEDIA_TYPE *type, const BYTE *bytes, LONG size);
/* Draws the picture where it belongs in a window, and the border around it. */
void draw(shower *self, HWND window, HDC to);
void draw_now(shower *self);
/* The picture as a bitmap in memory; the size alone when `out` is NULL. */
HRESULT pack_picture(shower *self, LONG *size, BYTE *out);

/* ---- the window ---- */

HRESULT open_window(shower *self);
void close_window(shower *self);
void set_window_tables(shower *self);
void set_plain_tables(shower *self);

ULONG reference_shower(shower *self);
ULONG release_shower(shower *self);
HRESULT query_shower(shower *self, REFIID iid, void **out);
