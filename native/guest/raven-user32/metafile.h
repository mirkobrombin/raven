/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
#ifndef RAVEN_METAFILE_H
#define RAVEN_METAFILE_H

#include <windows.h>

/* Memory of the process heap. */
void *gdi_allocate(SIZE_T size);
void gdi_free(void *memory);

/* The bytes of a metafile in memory of the process heap, and how many there are. */
BYTE *metafile_bytes(HGDIOBJ file, BOOL enhanced, UINT *size);

/* The image of a metafile record selected into a memory context: 32 bits a pixel, with its rows as the record has them. */
typedef struct {
	HDC dc;
	HBITMAP bitmap;
	HGDIOBJ previous;
	int width, height;
} record_image;

BOOL open_image(record_image *image, const BITMAPINFO *info, const void *bits, UINT usage);
void close_image(record_image *image);

/* How long the header of a packed bitmap is, with its masks and colours. */
UINT bitmap_header_size(const BITMAPINFO *info, UINT usage);

#endif
