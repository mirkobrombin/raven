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

static HRESULT WINAPI track_set_label(void *iface, HSTRING label)
{
	HSTRING copy = NULL;
	const HRESULT result = WindowsDuplicateString(label, &copy);
	if (SUCCEEDED(result)) {
		WindowsDeleteString(track_at(iface)->label);
		track_at(iface)->label = copy;
	}
	return result;
}

static HRESULT WINAPI track_label(void *iface, HSTRING *out) { return out ? WindowsDuplicateString(track_at(iface)->label, out) : E_POINTER; }
static HRESULT WINAPI track_encoding(void *iface, void **out) { return missing("MediaTrack.GetEncodingProperties"); }
static HRESULT WINAPI track_item(void *iface, void **out) { return answer_null(out); }
static HRESULT WINAPI track_support(void *iface, void **out) { return missing("MediaTrack.SupportInfo"); }

TABLE(track_table, 0, INSPECTABLE, (const void *)track_id, (const void *)track_language, (const void *)track_kind,
	(const void *)track_set_label, (const void *)track_label);
/* IVideoTrack and IAudioTrack are alike. */
TABLE(known_track_table, 1, INSPECTABLE, (const void *)event_add, (const void *)event_remove, (const void *)track_encoding,
	(const void *)track_item, (const void *)track_name, (const void *)track_support);
static const struct face_iid video_iids[] = {{&iid_track, 0}, {&iid_video_track, 1}, {NULL, 0}};
static const struct face_iid audio_iids[] = {{&iid_track, 0}, {&iid_audio_track, 1}, {NULL, 0}};
static const struct kind track_kinds[KINDS] = {{"AudioTrack", L"Windows.Media.Core.AudioTrack", audio_iids, free_track},
	{"VideoTrack", L"Windows.Media.Core.VideoTrack", video_iids, free_track}};

/* ---- A list of tracks ---- */

static struct track_list *list_at(void *iface) { return (struct track_list *)owner(iface); }

static void free_list(struct object *base)
{
	struct track_list *self = (struct track_list *)base;
	if (self->track)
		release(face_of(&self->track->base, 0));
	listeners_free(&self->changed);
}

static HRESULT WINAPI list_get(void *iface, UINT32 index, void **out)
{
	struct track *const track = list_at(iface)->track;
	if (!out)
		return E_POINTER;
	*out = NULL;
	if (!track || index)
		return E_BOUNDS;
	reference(*out = face_of(&track->base, 0));
	return S_OK;
}

static HRESULT WINAPI list_size(void *iface, UINT32 *out) { return out ? (*out = list_at(iface)->track != NULL, S_OK) : E_POINTER; }

static HRESULT WINAPI list_index(void *iface, void *item, UINT32 *index, boolean *out)
{
	struct track *const track = list_at(iface)->track;
	if (!index)
		return E_POINTER;
	*index = 0;
	return answer_flag(out, track && item && face_of(&track->base, 0) == item);
}

static HRESULT WINAPI list_many(void *iface, UINT32 start, UINT32 room, void **out, UINT32 *count)
{
	if (!count || (room && !out))
		return E_POINTER;
	*count = 0;
	if (start > (list_at(iface)->track != NULL))
		return E_BOUNDS;
	if (room && SUCCEEDED(list_get(iface, start, out)))
		*count = 1;
	return S_OK;
}

static HRESULT WINAPI list_first(void *iface, void **out)
{
	struct track_list *self = list_at(iface);
	IInspectable *item = self->track ? face_of(&self->track->base, 0) : NULL;
	return out ? winrt_items(self->kind == VIDEO ? &video_items : &audio_items, &item, item != NULL, TRUE, out) : E_POINTER;
}

static HRESULT WINAPI list_add_changed(void *iface, void *handler, INT64 *token) { return listeners_add(&list_at(iface)->changed, handler, token); }
static HRESULT WINAPI list_remove_changed(void *iface, INT64 token) { return listeners_remove(&list_at(iface)->changed, token); }

/* No track is chosen with -1. */
static HRESULT WINAPI list_choose(void *iface, INT32 index)
{
	struct track_list *self = list_at(iface);
	if (index < -1 || index >= (self->track != NULL))
		return E_INVALIDARG;
	if (index == self->chosen)
		return S_OK;
	self->chosen = index;
	listeners_raise(&self->changed, face_of(&self->base, 0), NULL);
	return S_OK;
}

static HRESULT WINAPI list_chosen(void *iface, INT32 *out) { return out ? (*out = list_at(iface)->chosen, S_OK) : E_POINTER; }

TABLE(list_table, 0, INSPECTABLE, (const void *)list_get, (const void *)list_size, (const void *)list_index, (const void *)list_many);
TABLE(list_iterable_table, 1, INSPECTABLE, (const void *)list_first);
TABLE(list_choice_table, 2, INSPECTABLE, (const void *)list_add_changed, (const void *)list_remove_changed, (const void *)list_choose,
	(const void *)list_chosen);
static const struct face_iid video_list_iids[] = {{&iid_videos, 0}, {&iid_video_iterable, 1}, {&iid_track_choice, 2}, {NULL, 0}};
static const struct face_iid audio_list_iids[] = {{&iid_audios, 0}, {&iid_audio_iterable, 1}, {&iid_track_choice, 2}, {NULL, 0}};
static const struct kind list_kinds[KINDS] = {
	{"MediaPlaybackAudioTrackList", L"Windows.Media.Playback.MediaPlaybackAudioTrackList", audio_list_iids, free_list},
	{"MediaPlaybackVideoTrackList", L"Windows.Media.Playback.MediaPlaybackVideoTrackList", video_list_iids, free_list}};

static struct track_list *new_list(INT32 kind)
{
	static const void *const *const tables[] = {list_table.slots, list_iterable_table.slots, list_choice_table.slots};
	struct track_list *self = make(sizeof *self, &list_kinds[kind], tables, ARRAYSIZE(tables));
	if (self) {
		self->kind = kind;
		self->chosen = -1;
	}
	return self;
}

/* ---- That the first track of a list came ---- */

static HRESULT WINAPI change_kind(void *iface, INT32 *out) { return out ? (*out = 1, S_OK) : E_POINTER; }
static HRESULT WINAPI change_index(void *iface, UINT32 *out) { return out ? (*out = 0, S_OK) : E_POINTER; }
TABLE(change_table, 0, INSPECTABLE, (const void *)change_kind, (const void *)change_index);
static const struct face_iid change_iids[] = {{&iid_vector_changed, 0}, {NULL, 0}};
static const struct kind change_kind_of = {"VectorChangedEventArgs", L"Windows.Foundation.Collections.IVectorChangedEventArgs", change_iids, NULL};
static struct object track_came = {{change_table.slots}, &change_kind_of, 1};

/* ---- The item ---- */

static struct media_item *item_at(void *iface) { return (struct media_item *)owner(iface); }

static void free_item(struct object *base)
{
	struct media_item *self = (struct media_item *)base, **at = &items;
	AcquireSRWLockExclusive(&items_lock);
	while (*at && *at != self)
		at = &(*at)->next;
	if (*at)
		*at = self->next;
	ReleaseSRWLockExclusive(&items_lock);
	for (INT32 kind = 0; kind < KINDS; ++kind) {
		if (self->lists[kind])
			release(face_of(&self->lists[kind]->base, 0));
		listeners_free(&self->tracks_changed[kind]);
	}
	listeners_free(&self->texts_changed);
	media_source_drop(self->source);
}

/* The pair of methods that add and remove a handler of an event of the item. */
#define ITEM_EVENT(name, event) \
	static HRESULT WINAPI add_##name(void *iface, void *handler, INT64 *token) { return listeners_add(&item_at(iface)->event, handler, token); } \
	static HRESULT WINAPI remove_##name(void *iface, INT64 token) { return listeners_remove(&item_at(iface)->event, token); }
ITEM_EVENT(audio_changed, tracks_changed[AUDIO])
ITEM_EVENT(video_changed, tracks_changed[VIDEO])
ITEM_EVENT(texts_changed, texts_changed)

static HRESULT answer_face(struct object *self, void **out)
{
	if (!out)
		return E_POINTER;
	reference(*out = face_of(self, 0));
	return S_OK;
}

/* The source starts with its object. */
static HRESULT WINAPI item_source(void *iface, void **out) { return answer_face((struct object *)item_at(iface)->source, out); }
static HRESULT WINAPI item_audios(void *iface, void **out) { return answer_face(&item_at(iface)->lists[AUDIO]->base, out); }
static HRESULT WINAPI item_videos(void *iface, void **out) { return answer_face(&item_at(iface)->lists[VIDEO]->base, out); }
/* Texts beside the pictures are not read, so there are none. */
static HRESULT WINAPI item_texts(void *iface, void **out) { return out ? winrt_items(&text_items, NULL, 0, FALSE, out) : E_POINTER; }

static HRESULT WINAPI item_breaks(void *iface, void **out) { return missing("MediaPlaybackItem.BreakSchedule"); }
static HRESULT WINAPI item_start(void *iface, INT64 *out) { return out ? (*out = item_at(iface)->start, S_OK) : E_POINTER; }

static HRESULT WINAPI item_limit(void *iface, void **out)
{
	const INT64 limit = item_at(iface)->limit;
	if (!out)
		return E_POINTER;
	*out = NULL;
	return limit ? winrt_box(&iid_time_reference, &limit, sizeof limit, out) : S_OK;
}

static HRESULT WINAPI item_skips(void *iface, boolean *out) { return answer_flag(out, item_at(iface)->skips); }
static HRESULT WINAPI item_set_skips(void *iface, boolean value) { return item_at(iface)->skips = value != 0, S_OK; }
static HRESULT WINAPI item_display(void *iface, void **out) { return missing("MediaPlaybackItem.GetDisplayProperties"); }
static HRESULT WINAPI item_set_display(void *iface, void *properties) { return missing("MediaPlaybackItem.ApplyDisplayProperties"); }
static HRESULT WINAPI item_disabled(void *iface, boolean *out) { return answer_flag(out, item_at(iface)->disabled); }
static HRESULT WINAPI item_set_disabled(void *iface, boolean value) { return item_at(iface)->disabled = value != 0, S_OK; }
static HRESULT WINAPI item_progress(void *iface, double *out) { return out ? (*out = 1, S_OK) : E_POINTER; }
static HRESULT WINAPI item_loaded(void *iface, INT32 *out) { return out ? (*out = item_at(iface)->loaded, S_OK) : E_POINTER; }
static HRESULT WINAPI item_set_loaded(void *iface, INT32 value) { return item_at(iface)->loaded = value, S_OK; }

TABLE(item_table, 0, INSPECTABLE, (const void *)add_audio_changed, (const void *)remove_audio_changed, (const void *)add_video_changed,
	(const void *)remove_video_changed, (const void *)add_texts_changed, (const void *)remove_texts_changed, (const void *)item_source,
	(const void *)item_audios, (const void *)item_videos, (const void *)item_texts);
TABLE(item2_table, 1, INSPECTABLE, (const void *)item_breaks, (const void *)item_start, (const void *)item_limit, (const void *)item_skips,
	(const void *)item_set_skips, (const void *)item_display, (const void *)item_set_display);
TABLE(item3_table, 2, INSPECTABLE, (const void *)item_disabled, (const void *)item_set_disabled, (const void *)item_progress,
	(const void *)item_loaded, (const void *)item_set_loaded);
TABLE(item_playback_table, 3, INSPECTABLE);
static const struct face_iid item_iids[] = {{&iid_item, 0}, {&iid_item2, 1}, {&iid_item3, 2}, {&iid_playback_source, 3}, {NULL, 0}};
static const struct kind item_kind = {"MediaPlaybackItem", L"Windows.Media.Playback.MediaPlaybackItem", item_iids, free_item};

struct media_item *media_item_of(void *iface)
{
	void *face = NULL;
	if (!iface || FAILED(((IUnknown *)iface)->lpVtbl->QueryInterface((IUnknown *)iface, &iid_item, &face)))
		return NULL;
	if (*(const void *const **)face == item_table.slots)
		return item_at(face);
	release(face);
	return NULL;
}

void media_item_drop(struct media_item *self)
{
	if (self)
		release(face_of(&self->base, 0));
}

struct media_source *media_item_source(struct media_item *self) { return self->source; }

void media_item_part(const struct media_item *self, INT64 *start, INT64 *limit)
{
	*start = self->start;
	*limit = self->limit;
}

void media_item_told(struct media_item *self, BOOL video, BOOL audio)
{
	static const void *const *const tables[] = {track_table.slots, known_track_table.slots};
	const BOOL has[KINDS] = {[AUDIO] = audio, [VIDEO] = video};
	for (INT32 kind = 0; kind < KINDS; ++kind) {
		struct track *track;
		if (!has[kind] || self->lists[kind]->track || !(track = make(sizeof *track, &track_kinds[kind], tables, ARRAYSIZE(tables))))
			continue;
		track->kind = kind;
		self->lists[kind]->chosen = 0;
		self->lists[kind]->track = track;
		listeners_raise(&self->tracks_changed[kind], face_of(&self->base, 0), face_of(&track_came, 0));
	}
}

/* ---- The class ---- */

/* The item of a source, with a reference unless it is on its way out. */
static struct media_item *find_item(const struct media_source *source)
{
	struct media_item *each = items;
	while (each && each->source != source)
		each = each->next;
	for (LONG refs = each ? each->base.refs : 0; refs;) {
		const LONG seen = InterlockedCompareExchange(&each->base.refs, refs + 1, refs);
		if (seen == refs)
			return each;
		refs = seen;
	}
	return NULL;
}

static HRESULT new_item(void *from, INT64 start, INT64 limit, void **out)
{
	static const void *const *const tables[] = {item_table.slots, item2_table.slots, item3_table.slots, item_playback_table.slots};
	struct media_source *source;
	struct media_item *self, *other;
	if (!out)
		return E_POINTER;
	*out = NULL;
	if (start < 0 || limit < 0 || !(source = media_source_of(from)))
		return E_INVALIDARG;
	if (!(self = make(sizeof *self, &item_kind, tables, ARRAYSIZE(tables)))) {
		media_source_drop(source);
		return E_OUTOFMEMORY;
	}
	self->source = source;
	self->start = start;
	self->limit = limit;
	self->skips = TRUE;
	self->lists[AUDIO] = new_list(AUDIO);
	self->lists[VIDEO] = new_list(VIDEO);
	AcquireSRWLockExclusive(&items_lock);
	other = find_item(source);
	if (!other) {
		self->next = items;
		items = self;
	}
	ReleaseSRWLockExclusive(&items_lock);
	const HRESULT result = other ? E_INVALIDARG : self->lists[AUDIO] && self->lists[VIDEO] ? S_OK : E_OUTOFMEMORY;
	media_item_drop(other);
	if (SUCCEEDED(result))
		*out = face_of(&self->base, 0);
	else
		media_item_drop(self);
	return result;
}

static HRESULT WINAPI item_create(void *iface, void *source, void **out) { return new_item(source, 0, 0, out); }
static HRESULT WINAPI item_create_from(void *iface, void *source, INT64 start, void **out) { return new_item(source, start, 0, out); }
static HRESULT WINAPI item_create_part(void *iface, void *source, INT64 start, INT64 limit, void **out)
{
	return new_item(source, start, limit, out);
}

static HRESULT WINAPI item_find(void *iface, void *from, void **out)
{
	struct media_source *source;
	struct media_item *found;
	if (!out)
		return E_POINTER;
	*out = NULL;
	if (!(source = media_source_of(from)))
		return E_INVALIDARG;
	AcquireSRWLockShared(&items_lock);
	found = find_item(source);
	ReleaseSRWLockShared(&items_lock);
	media_source_drop(source);
	*out = found ? face_of(&found->base, 0) : NULL;
	return S_OK;
}

TABLE(item_activation_table, 0, FACTORY);
TABLE(item_factory_table, 1, INSPECTABLE, (const void *)item_create);
TABLE(item_factory2_table, 2, INSPECTABLE, (const void *)item_create_from, (const void *)item_create_part);
TABLE(item_statics_table, 3, INSPECTABLE, (const void *)item_find);
static const struct face_iid item_class_iids[] = {{&iid_factory, 0}, {&iid_item_factory, 1}, {&iid_item_factory2, 2}, {&iid_item_statics, 3},
	{NULL, 0}};
static const struct kind item_class_kind = {"MediaPlaybackItem", L"Windows.Media.Playback.MediaPlaybackItem", item_class_iids, NULL};
struct object media_item_class = {{item_activation_table.slots, item_factory_table.slots, item_factory2_table.slots, item_statics_table.slots},
	&item_class_kind, 1};
