/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* What the parts of mfh264enc.dll share: the transforms that encode pictures as H.264 and HEVC. */
#pragma once

#define COBJMACROS
#include <windows.h>
#include <mfapi.h>
#include <mferror.h>
#include <mfidl.h>
#include <mftransform.h>
#include <icodecapi.h>
#include "../../nt/raven_media.h"

#define EXPORT __declspec(dllexport)

enum { TAKES, MAKES };

/* What ICodecAPI sets. */
typedef enum { RATE_CONTROL, QUALITY, CARE, MEAN_RATE, MAX_RATE, DISTANCE, BETWEEN, AT_ONCE, SETTINGS } setting;

typedef struct {
	IMFTransform transform;
	ICodecAPI codec;
	LONG references;
	CRITICAL_SECTION lock;
	BOOL hevc;
	IMFAttributes *attributes;
	IMFMediaType *types[2];
	/* The same for the host: what comes in and what goes out. */
	RavenMediaTrack track;
	UINT32 profile, settings[SETTINGS];
	/* The stream on the host, from the first picture on until all of it was taken. */
	HANDLE media, news;
	BOOL draining;
	/* The pictures that went in and did not come out. */
	UINT32 inside;
	/* The parameter sets, once a stream was looked at. */
	BYTE *header;
	UINT32 header_size;
} encoder;

extern ICodecAPIVtbl codec_table;
void default_settings(encoder *self);
/* A setting changed: the parameter sets may be others. */
void forget_header(encoder *self);
