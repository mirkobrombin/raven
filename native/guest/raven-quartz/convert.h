/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven quartz component: what the filters that change a stream share. Each has an input, an output, and samples of its own behind it. */
#pragma once

#include "quartz.h"

typedef struct converter converter;

typedef struct {
	const WCHAR *input_name, *output_name;
	/* Whether the input can have the type, and with it the output another one; the error is what a connection gets. */
	HRESULT (*takes)(converter *self, const AM_MEDIA_TYPE *type);
	HRESULT (*gives)(converter *self, const AM_MEDIA_TYPE *type);
	/* The types of the output, once the input has one. */
	HRESULT (*offer)(converter *self, ULONG index, AM_MEDIA_TYPE *out);
	/* The input has its type now, and has none any more. */
	HRESULT (*joined)(converter *self);
	void (*left)(converter *self);
	/* The size of a buffer behind the output. */
	LONG (*room)(converter *self);
	/* Before the first sample and after the last, and around every change of a type while samples come. */
	HRESULT (*begin)(converter *self);
	void (*end)(converter *self);
	HRESULT (*convert)(converter *self, IMediaSample *sample);
	/* What was held back is of no use after a flush. */
	void (*forget)(converter *self);
	HRESULT (*query)(converter *self, REFIID iid, void **out);
	HRESULT (*query_output)(converter *self, REFIID iid, void **out);
	void (*destroy)(converter *self);
	/* The types of the output without an input. */
	HRESULT (*offer_alone)(converter *self, ULONG index, AM_MEDIA_TYPE *out);
	/* Who gets the samples must not write to them. */
	BOOL keeps;
} conversion;

struct converter {
	filter filter;
	const conversion *how;
	IUnknown *seeking;
	/* Held while a sample is changed. */
	CRITICAL_SECTION busy;
	BOOL begun;
};

/* An object larger than the converter starts with it. */
converter *make_converter(SIZE_T size, REFCLSID identity, IUnknown *outer, const conversion *how);
static inline pin *input_of(converter *self) { return self->filter.pins[0]; }
static inline pin *output_of(converter *self) { return self->filter.pins[1]; }
/* A buffer for the output, whose type may change with it. */
HRESULT take_output(converter *self, IMediaSample **out);
/* The type of a picture like `like`, with another kind of pixels; NULL as the subtype takes it from the header. */
HRESULT picture_type(const AM_MEDIA_TYPE *like, const BITMAPINFOHEADER *header, const GUID *subtype, const void *behind, ULONG size, AM_MEDIA_TYPE *out);
/* The size of a picture whose lines end at a multiple of four bytes. */
static inline LONG size_of_lines(LONG width, LONG height, WORD bits) { return (magnitude(width) * bits + 31) / 32 * 4 * magnitude(height); }
