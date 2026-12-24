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
#include "pixels.h"

/* The device that mixers and presenters agree on. */
HRESULT device_kind(IID *out);

HRESULT make_mixer(IMFTransform **out);
HRESULT make_presenter(IMFVideoPresenter **out);
