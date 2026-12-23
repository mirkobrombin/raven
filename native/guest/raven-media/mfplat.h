/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven Media Foundation component: what the parts of mfplat.dll share. */
#pragma once

#define INITGUID
#define COBJMACROS
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <mfapi.h>
#include <mferror.h>
#include <mfidl.h>
#include <mfobjects.h>
#include <propvarutil.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include "mfattributes.h"

/* The errors of the device manager, which mferror.h does not have. */
#define DXGI_DEVICE_NOT_INITIALIZED ((HRESULT)0x80041000)
#define DXGI_NEW_VIDEO_DEVICE ((HRESULT)0x80041001)
#define DXGI_VIDEO_DEVICE_LOCKED ((HRESULT)0x80041002)

static inline BOOL guid_equal(REFGUID left, REFGUID right)
{
	return !memcmp(left, right, sizeof(GUID));
}

/* Between the first MFStartup and the last MFShutdown, or while a component holds the platform. */
BOOL platform_running(void);
/* The media source over a file. */
HRESULT open_source(IMFByteStream *bytes, IMFMediaSource **out);
/* Drops the work that waits for a time or an event. */
void cancel_waiting_items(void);
