/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* What the media classes of the Windows Runtime component share: a source says where a film is, an item puts it in line to be played, and a
 * player plays either through the media engine. */
#ifndef RAVEN_TWINAPI_MEDIA_H
#define RAVEN_TWINAPI_MEDIA_H

#include "object.h"

/* Media Foundation, loaded with the first film; NULL when it does not start. */
struct media_foundation {
	HRESULT (WINAPI *create_attributes)(void **out, UINT32 size);
	HRESULT (WINAPI *stream_over)(IStream *stream, void **out);
};
const struct media_foundation *media_foundation(void);

/* The handlers of an event of an object that is used from several threads. */
struct listeners {
	SRWLOCK lock;
	struct handlers list;
};
HRESULT listeners_add(struct listeners *event, void *handler, INT64 *token);
HRESULT listeners_remove(struct listeners *event, INT64 token);
void listeners_raise(struct listeners *event, void *sender, void *arguments);
void listeners_free(struct listeners *event);

extern const IID iid_playback_source;

/* A source of this component behind any interface of it, with a reference, or NULL. */
struct media_source;
struct media_source *media_source_of(void *iface);
void media_source_drop(struct media_source *self);
/* The path or the address of its film, or NULL when it is a stream, and a new IMFByteStream over that stream, from its start. */
const WCHAR *media_source_address(const struct media_source *self);
HRESULT media_source_bytes(struct media_source *self, void **out);
/* What came of opening it; the length is in units of 100 nanoseconds. */
void media_source_opening(struct media_source *self);
void media_source_told(struct media_source *self, HRESULT error, INT64 length);
/* The IMediaSource2 of a new source over a Uri, a storage file or a stream. */
HRESULT media_source_from_uri(void *uri, void **out);
HRESULT media_source_from_file(void *file, void **out);
HRESULT media_source_from_stream(void *stream, void **out);

/* An item of this component behind any interface of it, with a reference, or NULL. */
struct media_item;
struct media_item *media_item_of(void *iface);
void media_item_drop(struct media_item *self);
struct media_source *media_item_source(struct media_item *self);
/* Where it begins and how long it may last at most; zero for all of it. */
void media_item_part(const struct media_item *self, INT64 *start, INT64 *limit);
/* The tracks of the film, once they are known. */
void media_item_told(struct media_item *self, BOOL video, BOOL audio);

extern struct object media_source_class, adaptive_source_class, media_item_class, media_player_class;

#endif
