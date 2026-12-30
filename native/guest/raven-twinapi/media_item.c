/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Windows.Media.Playback.MediaPlaybackItem: a source in line to be played, with the tracks a player found in it. A source belongs to at
 * most one item, which it can be asked for. */
#include "media.h"
#include "../raven-winrt/winrt.h"

static const IID iid_item = {0x047097d2, 0xe4af, 0x48ab, {0xb2, 0x83, 0x69, 0x29, 0xe6, 0x74, 0xec, 0xe2}};
static const IID iid_item2 = {0xd859d171, 0xd7ef, 0x4b81, {0xac, 0x1f, 0xf4, 0x04, 0x93, 0xcb, 0xb0, 0x91}};
static const IID iid_item3 = {0x0d328220, 0xb80a, 0x4d09, {0x9f, 0xf8, 0xf8, 0x70, 0x94, 0xa1, 0xc8, 0x31}};
static const IID iid_item_factory = {0x7133fce1, 0x1769, 0x4ff9, {0xa7, 0xc1, 0x38, 0xd2, 0xc4, 0xd4, 0x23, 0x60}};
static const IID iid_item_factory2 = {0xd77cdf3a, 0xb947, 0x4972, {0xb3, 0x5d, 0xad, 0xfb, 0x93, 0x1a, 0x71, 0xe6}};
static const IID iid_item_statics = {0x4b1be7f4, 0x4345, 0x403c, {0x8a, 0x67, 0xf5, 0xde, 0x91, 0xdf, 0x4c, 0x86}};
static const IID iid_track = {0x03e1fafc, 0xc931, 0x491a, {0xb4, 0x6b, 0xc1, 0x0e, 0xe8, 0xc2, 0x56, 0xb7}};
static const IID iid_video_track = {0x99f3b7f3, 0xe298, 0x4396, {0xbb, 0x6a, 0xa5, 0x1b, 0xe6, 0xa2, 0xa2, 0x0a}};
static const IID iid_audio_track = {0xf23b6e77, 0x3ef7, 0x40de, {0xb9, 0x43, 0x06, 0x8b, 0x13, 0x21, 0x70, 0x1d}};
static const IID iid_track_choice = {0x77206f1f, 0xc34f, 0x494f, {0x80, 0x77, 0x2b, 0xad, 0x9f, 0xf4, 0xec, 0xf1}};
static const IID iid_vector_changed = {0x575933df, 0x34fe, 0x4480, {0xaf, 0x15, 0x07, 0x69, 0x1f, 0x3d, 0x5d, 0x9b}};
static const IID iid_time_reference = {0x604d0c4c, 0x91de, 0x5c2a, {0x93, 0x5f, 0x36, 0x2f, 0x13, 0xea, 0xf8, 0x00}};
/* IVectorView<T>, IIterable<T> and IIterator<T> of VideoTrack, AudioTrack and TimedMetadataTrack. */
static const IID iid_videos = {0x200c6224, 0x0b43, 0x54fb, {0x99, 0x5f, 0xfd, 0x86, 0x88, 0xbf, 0x24, 0xde}};
static const IID iid_video_iterable = {0x84413442, 0xa2e3, 0x5e0f, {0x93, 0x6d, 0xbc, 0x40, 0xb0, 0xfb, 0x2d, 0xcd}};
static const IID iid_video_iterator = {0xee3d1e65, 0xc055, 0x50c1, {0xa8, 0xcd, 0x8b, 0x6e, 0xa9, 0x36, 0x4c, 0x2c}};
static const IID iid_audios = {0xe71ffa4a, 0x14a7, 0x5068, {0x89, 0x1c, 0x6e, 0x71, 0x7a, 0xf8, 0xbf, 0x8d}};
static const IID iid_audio_iterable = {0xb3be50a8, 0x9856, 0x5656, {0xab, 0x6d, 0xcd, 0x58, 0xf9, 0xde, 0x0a, 0x4f}};
static const IID iid_audio_iterator = {0x365dc6b3, 0x8627, 0x5a85, {0xaf, 0xe4, 0x60, 0xda, 0xc3, 0xe8, 0xcb, 0x00}};
static const IID iid_texts = {0x0313ae7a, 0x2803, 0x5d45, {0xb5, 0xa1, 0xa0, 0xfc, 0x5c, 0xd5, 0x5e, 0x7c}};
static const IID iid_text_iterable = {0x150a4454, 0x03bb, 0x5dd1, {0x81, 0x53, 0x6a, 0x60, 0x0e, 0x85, 0x1f, 0x71}};
static const IID iid_text_iterator = {0x17f06f1c, 0xad68, 0x59eb, {0xb4, 0xe8, 0xc8, 0xfb, 0x28, 0xda, 0x23, 0xf8}};

static const struct winrt_items_kind video_items = {&iid_videos, &iid_video_iterable, &iid_video_iterator, FALSE, NULL};
static const struct winrt_items_kind audio_items = {&iid_audios, &iid_audio_iterable, &iid_audio_iterator, FALSE, NULL};
static const struct winrt_items_kind text_items = {&iid_texts, &iid_text_iterable, &iid_text_iterator, FALSE, NULL};

/* The kinds of tracks, by the numbers of MediaTrackKind. */
enum { AUDIO, VIDEO, KINDS };

/* Which item a source belongs to, and what an item holds. */
static SRWLOCK items_lock = SRWLOCK_INIT;
static struct media_item *items;

struct track {
	struct object base;
	INT32 kind;
	HSTRING label;
};

/* The tracks of one kind; a film has one at most here. The list stays when they come. */
struct track_list {
	struct object base;
	INT32 kind;
	struct track *track;
	INT32 chosen;
	struct listeners changed;
};

struct media_item {
	struct object base;
	struct media_item *next;
	struct media_source *source;
	INT64 start, limit;
	boolean skips, disabled;
	INT32 loaded;
	struct track_list *lists[KINDS];
	struct listeners tracks_changed[KINDS], texts_changed;
};

/* ---- A track ---- */

static struct track *track_at(void *iface) { return (struct track *)owner(iface); }

static void free_track(struct object *base) { WindowsDeleteString(((struct track *)base)->label); }

static HRESULT empty_text(HSTRING *out) { return out ? (*out = NULL, S_OK) : E_POINTER; }

static HRESULT WINAPI track_id(void *iface, HSTRING *out)
{
	return out ? WindowsCreateString(track_at(iface)->kind == VIDEO ? L"1" : L"2", 1, out) : E_POINTER;
}

static HRESULT WINAPI track_language(void *iface, HSTRING *out) { return empty_text(out); }
static HRESULT WINAPI track_name(void *iface, HSTRING *out) { return empty_text(out); }
static HRESULT WINAPI track_kind(void *iface, INT32 *out) { return out ? (*out = track_at(iface)->kind, S_OK) : E_POINTER; }
