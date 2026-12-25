/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* What the parts of mfplay.dll share. */
#ifndef RAVEN_MFPLAY_H
#define RAVEN_MFPLAY_H

#define COBJMACROS
#undef WINVER
#undef _WIN32_WINNT
#define WINVER 0x0A00
#define _WIN32_WINNT 0x0A00
#include <windows.h>
#include <mfapi.h>
#include <mferror.h>
#include <mfidl.h>
#include <evr.h>
#include <mfplay.h>

#define EXPORT __declspec(dllexport)

typedef struct player player;

typedef struct {
	IMFPMediaItem face;
	LONG references;
	player *owner;
	WCHAR *url;
	IUnknown *object;
	IMFMediaSource *source;
	IMFPresentationDescriptor *streams;
	/* What takes each stream when the program chose that itself. */
	IUnknown **sinks;
	DWORD count;
	DWORD_PTR user;
	/* Zero for the source's own start and end. */
	LONGLONG start, stop;
} item;

void *grab(SIZE_T size);
void drop(void *memory);

/* Opens an address or takes an object: a media source or a byte stream. */
HRESULT make_item(player *owner, const WCHAR *url, IUnknown *object, DWORD_PTR user, item **out);
/* NULL for an item of somebody else. */
item *own_item(IMFPMediaItem *face);
BOOL stream_kind(item *self, DWORD index, GUID *major, BOOL *selected);

/* A player stays in memory while its items, its session or messages need it, after the program let it go. */
void hold_player(player *self);
void leave_player(player *self);
HRESULT program_player(player *self, IMFPMediaPlayer **out);

#endif
