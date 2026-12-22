/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven shell component: what the parts that embed objects share: whole reads and writes of a stream, copies of data, the pictures kept of
 * an object, and the classes the system's own handler serves. */
#pragma once

#include <windows.h>
#include <ole2.h>

/* All the bytes or an error. */
HRESULT raven_read(IStream *stream, void *to, ULONG size);
HRESULT raven_write(IStream *stream, const void *from, ULONG size);

/* A copy of a medium the caller releases, whoever released the first. */
HRESULT raven_copy_medium(const FORMATETC *format, const STGMEDIUM *from, STGMEDIUM *to);
/* The medium a clipboard format travels in when it is drawn; TYMED_NULL for formats that are not pictures. */
DWORD raven_picture_medium(CLIPFORMAT format);
/* The size of a picture in hundredths of a millimetre. */
BOOL raven_picture_extent(CLIPFORMAT format, const STGMEDIUM *medium, SIZEL *out);
HRESULT raven_draw_picture(CLIPFORMAT format, const STGMEDIUM *medium, HDC dc, const RECTL *bounds);
/* A device independent bitmap in global memory from a bitmap. */
HGLOBAL raven_dib_of(HBITMAP bitmap);

/* The data behind a handle as bytes in memory of the process heap, how many they are, and a handle to such data. */
BYTE *raven_handle_bytes(CLIPFORMAT format, HANDLE handle, ULONG *size);
ULONG raven_handle_size(CLIPFORMAT format, HANDLE handle);
HANDLE raven_handle_from(CLIPFORMAT format, const BYTE *bytes, ULONG size);

/* One picture in a stream, in the form [MS-OLEDS] gives the streams "\2OlePres000" and on. */
HRESULT raven_save_picture(IStream *stream, const FORMATETC *format, DWORD flags, const STGMEDIUM *medium);
HRESULT raven_load_picture(IStream *stream, FORMATETC *format, DWORD *flags, STGMEDIUM *medium);

typedef enum { STATIC_NONE, STATIC_METAFILE, STATIC_DIB, STATIC_ENHANCED } static_kind;
/* Which picture without a program a class stands for, and the class of a picture. */
static_kind raven_static_class(REFCLSID clsid);
const CLSID *raven_class_of_static(static_kind kind);
/* The classes the system's handler serves by itself: links and pictures without a program. */
BOOL raven_handler_class(REFCLSID clsid);
extern const CLSID raven_link_class;
