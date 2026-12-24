/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven evr component: what the parts of evr.dll share. */
#pragma once

#include "../raven-mf/mf.h"
#include <d3d9.h>
#include <dshow.h>
#include <evcode.h>
/* mfapi.h declares this one as well, which would leave a copy in every object file that the linker does not merge. */
#define MR_BUFFER_SERVICE evr_buffer_service
#include <evr.h>
#undef MR_BUFFER_SERVICE
#include <mftransform.h>

/* A picture in one of the formats that decoders deliver. The stride is negative when the last line comes first in memory, and `bytes` is
 * then still the start of the first line shown. */
typedef struct {
	DWORD format;
	const BYTE *bytes;
	UINT32 width, height;
	LONG stride;
	/* The colours are those of high definition video. */
	BOOL high;
} picture;

BOOL picture_known(DWORD format);
/* How many bytes a picture takes with that distance between its lines. */
SIZE_T picture_size(DWORD format, UINT32 height, LONG stride);
/* Draws the picture over a whole image of 32 bits a pixel, `width` by `height`. */
HRESULT draw_picture(const picture *from, BYTE *to, LONG pitch, UINT32 width, UINT32 height);

/* The device that mixers and presenters agree on. */
HRESULT device_kind(IID *out);

HRESULT make_mixer(IMFTransform **out);
HRESULT make_presenter(IMFVideoPresenter **out);
