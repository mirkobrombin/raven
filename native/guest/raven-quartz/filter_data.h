/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven quartz component: what a filter takes and gives, in the form it is kept in the registry. */
#pragma once

#include "quartz.h"

/* How FilterData starts: then come the pins, each with its types and media, and the identifiers those point at. */
typedef struct {
	DWORD version, merit, pins, unused;
} data_head;

typedef struct {
	char mark[4];
	DWORD flags, instances, types, media, category;
} data_pin;

typedef struct {
	char mark[4];
	DWORD unused, major, minor;
} data_type;

enum { HAS_OUTPUT = REG_PINFLAG_B_OUTPUT, SHOWS = REG_PINFLAG_B_RENDERER };

typedef struct {
	const BYTE *bytes;
	DWORD size, at, pins;
} reader;

/* A part of the data that lies inside of it, or NULL. */
static inline const void *part(const reader *self, DWORD at, DWORD size) { return size <= self->size && at <= self->size - size ? self->bytes + at : NULL; }

/* The next pin of the data and its types; NULL after the last and where the data makes no sense. */
const data_pin *next_pin(reader *self, const data_type **types);
/* The data that describes a filter, from LocalAlloc. */
HRESULT pack_filter(const REGFILTER2 *filter, BYTE **out, DWORD *size);
/* The description again, as one block from CoTaskMemAlloc. */
HRESULT unpack_filter(const BYTE *bytes, DWORD size, REGFILTER2 **out);
/* The data of a filter that was registered through the older interface, which keeps its pins and types as keys of the class. */
HRESULT pack_older_filter(const WCHAR *class, BYTE **out, DWORD *size);

/* An interface of the mappers that is in no header: the description read from the registry's form, and written in it. */
typedef struct IAMFilterData IAMFilterData;
typedef struct {
	HRESULT (WINAPI *QueryInterface)(IAMFilterData *self, REFIID iid, void **out);
	ULONG (WINAPI *AddRef)(IAMFilterData *self);
	ULONG (WINAPI *Release)(IAMFilterData *self);
	HRESULT (WINAPI *ParseFilterData)(IAMFilterData *self, BYTE *bytes, ULONG size, BYTE **out);
	HRESULT (WINAPI *CreateFilterData)(IAMFilterData *self, REGFILTER2 *filter, BYTE **out, ULONG *size);
} IAMFilterDataVtbl;
struct IAMFilterData {
	IAMFilterDataVtbl *lpVtbl;
};
