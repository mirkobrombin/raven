/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven quartz component: the picture in a sample of video, as its type describes it. */
#pragma once

#include "quartz.h"
#include "../raven-evr/pixels.h"

/* Whether pictures of the type can be drawn. */
BOOL shows(const AM_MEDIA_TYPE *type);
/* The subtypes of those, best first; NULL after the last. */
const GUID *shown_subtype(ULONG index);
/* The part of the picture that is meant to be seen. */
RECT visible(const AM_MEDIA_TYPE *type, const BITMAPINFOHEADER *header);
/* The picture in the bytes of a sample whose type `shows` accepts, with all of its lines, and the part of it that is meant to be seen. */
HRESULT frame_of(const AM_MEDIA_TYPE *type, const BYTE *bytes, LONG size, picture *out, RECT *shown);
