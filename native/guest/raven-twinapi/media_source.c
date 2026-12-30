/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Windows.Media.Core.MediaSource: a film at an address, in a storage file or in a stream, which a player opens or the program itself with
 * OpenAsync. AdaptiveMediaSource is there for programs that try it first: no manifest is supported, so its operations end as those for a
 * plain film do on Windows, with UnsupportedManifestContentType, and the program goes on with a MediaSource. */
#include "media.h"
#include "../raven-winrt/winrt.h"
#include <mfapi.h>
#include <mferror.h>
#include <mfidl.h>
#include <mfreadwrite.h>

#ifndef RO_E_CLOSED
#define RO_E_CLOSED ((HRESULT)0x80000013)
#endif

typedef __x_ABI_CWindows_CFoundation_CIUriRuntimeClass uri_type;
typedef winrt_random_stream random_type;

static const IID iid_random_stream = {0x905a0fe1, 0xbc53, 0x11df, {0x8c, 0x49, 0x00, 0x1e, 0x4f, 0xc6, 0x86, 0xda}};
static const IID iid_source2 = {0x2eb61048, 0x655f, 0x4c37, {0xb8, 0x13, 0xb4, 0xe4, 0x5d, 0xfa, 0x0a, 0xbe}};
static const IID iid_source3 = {0xb59f0d9b, 0x4b6e, 0x41ed, {0xbb, 0xb4, 0x7c, 0x75, 0x09, 0xa9, 0x94, 0xad}};
static const IID iid_source4 = {0xbdafad57, 0x8eff, 0x4c63, {0x85, 0xa6, 0x84, 0xde, 0x0a, 0xe3, 0xe4, 0xf2}};
static const IID iid_source5 = {0x331a22ae, 0xed2e, 0x4a22, {0x94, 0xc8, 0xb7, 0x43, 0xa9, 0x2b, 0x30, 0x22}};
static const IID iid_source_statics = {0xf77d6fa4, 0x4652, 0x410e, {0xb1, 0xd8, 0xe9, 0xa5, 0xe2, 0x45, 0xa4, 0x5c}};
static const IID iid_source_error = {0x5c0a8965, 0x37c5, 0x4e9d, {0x8d, 0x21, 0x1c, 0xde, 0xe9, 0x0c, 0xec, 0xc6}};
static const IID iid_opened_args = {0xfc682ceb, 0xe281, 0x477c, {0xa8, 0xe0, 0x1a, 0xcd, 0x65, 0x41, 0x14, 0xc8}};
static const IID iid_state_args = {0x0a30af82, 0x9071, 0x4bac, {0xbc, 0x39, 0xca, 0x2a, 0x93, 0xb7, 0x17, 0xa9}};
static const IID iid_adaptive_statics = {0x50a6bd5d, 0x66ef, 0x4cd3, {0x95, 0x79, 0x9e, 0x66, 0x05, 0x07, 0xdc, 0x3f}};
static const IID iid_adaptive_result = {0x4686b6b2, 0x800f, 0x4e31, {0x90, 0x93, 0x76, 0xd4, 0x78, 0x20, 0x13, 0xe7}};
static const IID iid_adaptive_result2 = {0x1c3243bf, 0x1c44, 0x404b, {0xa2, 0x01, 0xdf, 0x45, 0xac, 0x78, 0x98, 0xe8}};
/* IAsyncOperation<AdaptiveMediaSourceCreationResult> and IReference<TimeSpan>. */
static const IID iid_adaptive_operation = {0xbe0bcc1d, 0xd606, 0x59d2, {0xb2, 0xf9, 0xff, 0x20, 0x45, 0x43, 0xda, 0x12}};
static const IID iid_time_reference = {0x604d0c4c, 0x91de, 0x5c2a, {0x93, 0x5f, 0x36, 0x2f, 0x13, 0xea, 0xf8, 0x00}};
static const IID iid_closable = {0x30d5a829, 0x7fa4, 0x4026, {0x83, 0xbb, 0xd7, 0x5b, 0xae, 0x4e, 0xa9, 0x9e}};
/* MF_PD_DURATION. */
static const GUID film_length = {0x6c990d33, 0xbb8e, 0x477a, {0x85, 0x98, 0x0d, 0x5d, 0x96, 0xfc, 0xd8, 0x8a}};
const IID iid_playback_source = {0xef9dc2bc, 0x9317, 0x4696, {0xb0, 0x51, 0x2b, 0xad, 0x64, 0x31, 0x77, 0xb5}};

enum { INITIAL, OPENING, OPENED, FAILED_TO_OPEN, CLOSED, UNSUPPORTED_MANIFEST = 3 };

/* ---- What the media classes share ---- */

static BOOL CALLBACK start_foundation(INIT_ONCE *once, void *parameter, void **context)
{
	static struct media_foundation functions;
	HRESULT (WINAPI *start)(ULONG, DWORD);
	const HMODULE platform = LoadLibraryW(L"mfplat.dll");
	if (!platform)
		return TRUE;
	start = (HRESULT (WINAPI *)(ULONG, DWORD))GetProcAddress(platform, "MFStartup");
	functions.create_attributes = (HRESULT (WINAPI *)(void **, UINT32))GetProcAddress(platform, "MFCreateAttributes");
	functions.stream_over = (HRESULT (WINAPI *)(IStream *, void **))GetProcAddress(platform, "MFCreateMFByteStreamOnStream");
	if (start && functions.create_attributes && functions.stream_over && SUCCEEDED(start(MF_VERSION, MFSTARTUP_FULL)))
		*context = &functions;
	return TRUE;
}

const struct media_foundation *media_foundation(void)
{
	static INIT_ONCE once = INIT_ONCE_STATIC_INIT;
	void *functions = NULL;
	InitOnceExecuteOnce(&once, start_foundation, NULL, &functions);
	return functions;
}

HRESULT listeners_add(struct listeners *event, void *handler, INT64 *token)
{
	AcquireSRWLockExclusive(&event->lock);
	const HRESULT result = handlers_add(&event->list, handler, token);
	ReleaseSRWLockExclusive(&event->lock);
	return result;
}

HRESULT listeners_remove(struct listeners *event, INT64 token)
{
	AcquireSRWLockExclusive(&event->lock);
	const HRESULT result = handlers_remove(&event->list, token);
	ReleaseSRWLockExclusive(&event->lock);
	return result;
}

/* A handler may add and remove handlers, so the lock is not held while it runs. */
void listeners_raise(struct listeners *event, void *sender, void *arguments)
{
	struct handlers copy = {NULL, 0, 0};
	AcquireSRWLockShared(&event->lock);
	if (event->list.count && (copy.entries = ALLOC(event->list.count * sizeof *copy.entries))) {
		copy.count = copy.capacity = event->list.count;
		for (UINT32 index = 0; index < copy.count; ++index) {
			copy.entries[index] = event->list.entries[index];
			reference(copy.entries[index].handler);
		}
	}
	ReleaseSRWLockShared(&event->lock);
	if (!copy.count)
		return;
	handlers_raise(&copy, sender, arguments);
	handlers_clear(&copy);
}

void listeners_free(struct listeners *event)
{
	if (event->list.entries)
		handlers_clear(&event->list);
}

/* ---- Two numbers, which the arguments of the events hold ---- */

struct numbers {
	struct object base;
	INT32 first, second;
	void *error;
};

static void free_numbers(struct object *base) { release(((struct numbers *)base)->error); }

static HRESULT WINAPI first_number(void *iface, INT32 *out)
{
	return out ? (*out = ((struct numbers *)owner(iface))->first, S_OK) : E_POINTER;
}

static HRESULT WINAPI second_number(void *iface, INT32 *out)
{
	return out ? (*out = ((struct numbers *)owner(iface))->second, S_OK) : E_POINTER;
}

static HRESULT WINAPI held_error(void *iface, void **out)
{
	if (!out)
		return E_POINTER;
	reference(*out = ((struct numbers *)owner(iface))->error);
	return S_OK;
}

static HRESULT WINAPI no_object(void *iface, void **out) { return answer_null(out); }

static void *make_numbers(const struct kind *kind, const void *const *const *tables, size_t count, INT32 first, INT32 second)
{
	struct numbers *self = make(sizeof *self, kind, tables, count);
	if (!self)
		return NULL;
	self->first = first;
	self->second = second;
	return face_of(&self->base, 0);
}

TABLE(error_table, 0, INSPECTABLE, (const void *)first_number);
static const struct face_iid error_iids[] = {{&iid_source_error, 0}, {NULL, 0}};
static const struct kind error_kind = {"MediaSourceError", L"Windows.Media.Core.MediaSourceError", error_iids, free_numbers};
TABLE(opened_table, 0, INSPECTABLE, (const void *)held_error);
static const struct face_iid opened_iids[] = {{&iid_opened_args, 0}, {NULL, 0}};
static const struct kind opened_kind = {"MediaSourceOpenOperationCompletedEventArgs",
	L"Windows.Media.Core.MediaSourceOpenOperationCompletedEventArgs", opened_iids, free_numbers};
TABLE(state_table, 0, INSPECTABLE, (const void *)first_number, (const void *)second_number);
static const struct face_iid state_iids[] = {{&iid_state_args, 0}, {NULL, 0}};
static const struct kind state_kind = {"MediaSourceStateChangedEventArgs", L"Windows.Media.Core.MediaSourceStateChangedEventArgs", state_iids,
	free_numbers};

/* ---- A source ---- */

struct media_source {
	struct object base;
	SRWLOCK lock;
	WCHAR *address;
	random_type *stream;
	IUnknown *uri;
	struct property_set *properties;
	INT32 state;
	BOOL timed;
	INT64 length;
	struct listeners opened, changed;
};

static struct media_source *source_at(void *iface) { return (struct media_source *)owner(iface); }

static void free_source(struct object *base)
{
	struct media_source *self = (struct media_source *)base;
	listeners_free(&self->opened);
	listeners_free(&self->changed);
	if (self->properties)
		release(property_set_face(self->properties));
	release(self->stream);
	release(self->uri);
	FREE(self->address);
}

static void set_state(struct media_source *self, INT32 state)
{
	static const void *const *const tables[] = {state_table.slots};
	AcquireSRWLockExclusive(&self->lock);
	const INT32 before = self->state;
	self->state = state;
	ReleaseSRWLockExclusive(&self->lock);
	if (before == state)
		return;
	void *const arguments = make_numbers(&state_kind, tables, 1, before, state);
	if (arguments)
		listeners_raise(&self->changed, face_of(&self->base, 0), arguments);
	release(arguments);
}

void media_source_opening(struct media_source *self)
{
	if (self->state == INITIAL || self->state == FAILED_TO_OPEN)
		set_state(self, OPENING);
}

void media_source_told(struct media_source *self, HRESULT error, INT64 length)
{
	static const void *const *const tables[] = {opened_table.slots}, *const *const error_tables[] = {error_table.slots};
	if (self->state == OPENED || self->state == CLOSED)
		return;
	AcquireSRWLockExclusive(&self->lock);
	self->timed = SUCCEEDED(error) && length > 0;
	self->length = length;
	ReleaseSRWLockExclusive(&self->lock);
	set_state(self, SUCCEEDED(error) ? OPENED : FAILED_TO_OPEN);
	void *const arguments = make_numbers(&opened_kind, tables, 1, 0, 0);
	if (arguments && FAILED(error))
		((struct numbers *)owner(arguments))->error = make_numbers(&error_kind, error_tables, 1, error, 0);
	if (arguments)
		listeners_raise(&self->opened, face_of(&self->base, 0), arguments);
	release(arguments);
}

const WCHAR *media_source_address(const struct media_source *self) { return self->address; }

/* Each reader gets a stream of its own when the stream can be copied, so that none moves the place of another. */
HRESULT media_source_bytes(struct media_source *self, void **out)
{
	const struct media_foundation *foundation = media_foundation();
	random_type *own = NULL;
	IStream *stream = NULL;
	*out = NULL;
	if (!foundation || !self->stream)
		return E_FAIL;
	if (FAILED(self->stream->lpVtbl->CloneStream(self->stream, &own)) || !own)
		reference(own = self->stream);
	HRESULT result = own->lpVtbl->Seek(own, 0);
	if (SUCCEEDED(result))
		result = winrt_istream_over(own, &IID_IStream, (void **)&stream);
	if (SUCCEEDED(result))
		result = foundation->stream_over(stream, out);
	release(stream);
	release(own);
	return result;
}

static HRESULT WINAPI add_opened(void *iface, void *handler, INT64 *token) { return listeners_add(&source_at(iface)->opened, handler, token); }
static HRESULT WINAPI remove_opened(void *iface, INT64 token) { return listeners_remove(&source_at(iface)->opened, token); }
static HRESULT WINAPI add_changed(void *iface, void *handler, INT64 *token) { return listeners_add(&source_at(iface)->changed, handler, token); }
static HRESULT WINAPI remove_changed(void *iface, INT64 token) { return listeners_remove(&source_at(iface)->changed, token); }

static HRESULT WINAPI source_properties(void *iface, void **out)
{
	struct media_source *self = source_at(iface);
	if (!out)
		return E_POINTER;
	AcquireSRWLockExclusive(&self->lock);
	if (!self->properties)
		self->properties = property_set_make();
	*out = self->properties ? property_set_face(self->properties) : NULL;
	reference(*out);
	ReleaseSRWLockExclusive(&self->lock);
	return *out ? S_OK : E_OUTOFMEMORY;
}

/* NULL until the film was opened, and for one without an end. */
static HRESULT WINAPI source_length(void *iface, void **out)
{
	struct media_source *self = source_at(iface);
	if (!out)
		return E_POINTER;
	*out = NULL;
	return self->timed ? winrt_box(&iid_time_reference, &self->length, sizeof self->length, out) : S_OK;
}

static HRESULT WINAPI source_is_open(void *iface, boolean *out) { return answer_flag(out, source_at(iface)->state == OPENED); }
static HRESULT WINAPI source_texts(void *iface, void **out) { return missing("MediaSource.ExternalTimedTextSources"); }
static HRESULT WINAPI source_metadata(void *iface, void **out) { return missing("MediaSource.ExternalTimedMetadataTracks"); }

static HRESULT WINAPI source_state(void *iface, INT32 *out) { return out ? (*out = source_at(iface)->state, S_OK) : E_POINTER; }

static HRESULT WINAPI source_reset(void *iface)
{
	struct media_source *self = source_at(iface);
	self->timed = FALSE;
	set_state(self, INITIAL);
	return S_OK;
}

static HRESULT WINAPI source_uri(void *iface, void **out)
{
	if (!out)
		return E_POINTER;
	reference(*out = source_at(iface)->uri);
	return S_OK;
}

/* Reads what the film is, as a player would, without playing it. */
static HRESULT look_at(struct media_source *self, INT64 *length)
{
	HRESULT (WINAPI *from_address)(LPCWSTR, IMFAttributes *, IMFSourceReader **);
	HRESULT (WINAPI *from_bytes)(IMFByteStream *, IMFAttributes *, IMFSourceReader **);
	const HMODULE library = LoadLibraryW(L"mfreadwrite.dll");
	IMFSourceReader *reader = NULL;
	IMFByteStream *bytes = NULL;
	PROPVARIANT value;
	HRESULT result;
	if (!library || !media_foundation())
		return E_FAIL;
	from_address = (HRESULT (WINAPI *)(LPCWSTR, IMFAttributes *, IMFSourceReader **))GetProcAddress(library, "MFCreateSourceReaderFromURL");
	from_bytes = (HRESULT (WINAPI *)(IMFByteStream *, IMFAttributes *, IMFSourceReader **))GetProcAddress(library, "MFCreateSourceReaderFromByteStream");
	if (!from_address || !from_bytes)
		return E_FAIL;
	if (self->address)
		result = from_address(self->address, NULL, &reader);
	else if (SUCCEEDED(result = media_source_bytes(self, (void **)&bytes)))
		result = from_bytes(bytes, NULL, &reader);
	if (SUCCEEDED(result)) {
		ZeroMemory(&value, sizeof value);
		if (SUCCEEDED(IMFSourceReader_GetPresentationAttribute(reader, MF_SOURCE_READER_MEDIASOURCE, &film_length, &value)) && value.vt == VT_UI8)
			*length = value.uhVal.QuadPart;
	}
	release(reader);
	release(bytes);
	return result;
}

/* A film that cannot be opened is no failure of the operation: the state and the event say so. */
static HRESULT run_open(struct winrt_async *operation, void *context, union winrt_value *result)
{
	struct media_source *self = context;
	INT64 length = 0;
	if (self->state == OPENED)
		return S_OK;
	media_source_opening(self);
	const HRESULT error = look_at(self, &length);
	media_source_told(self, error, length);
	return S_OK;
}

static void end_open(void *context) { media_source_drop(context); }

static HRESULT WINAPI source_open(void *iface, void **out)
{
	struct media_source *self = source_at(iface);
	if (!out)
		return E_POINTER;
	*out = NULL;
	if (self->state == CLOSED)
		return RO_E_CLOSED;
	object_reference(iface);
	return winrt_action_start(run_open, self, end_open, out);
}

static HRESULT WINAPI source_close(void *iface)
{
	set_state(source_at(iface), CLOSED);
	return S_OK;
}

TABLE(source2_table, 0, INSPECTABLE, (const void *)add_opened, (const void *)remove_opened, (const void *)source_properties,
	(const void *)source_length, (const void *)source_is_open, (const void *)source_texts, (const void *)source_metadata);
TABLE(source3_table, 1, INSPECTABLE, (const void *)add_changed, (const void *)remove_changed, (const void *)source_state,
	(const void *)source_reset);
TABLE(source4_table, 2, INSPECTABLE, (const void *)no_object, (const void *)no_object, (const void *)no_object, (const void *)source_uri,
	(const void *)source_open);
TABLE(source5_table, 3, INSPECTABLE, (const void *)no_object);
TABLE(source_playback_table, 4, INSPECTABLE);
TABLE(source_closable_table, 5, INSPECTABLE, (const void *)source_close);
static const struct face_iid source_iids[] = {{&iid_source2, 0}, {&iid_source3, 1}, {&iid_source4, 2}, {&iid_source5, 3},
	{&iid_playback_source, 4}, {&iid_closable, 5}, {NULL, 0}};
static const struct kind source_kind = {"MediaSource", L"Windows.Media.Core.MediaSource", source_iids, free_source};

static struct media_source *new_source(void)
{
	static const void *const *const tables[] = {source2_table.slots, source3_table.slots, source4_table.slots, source5_table.slots,
		source_playback_table.slots, source_closable_table.slots};
	return make(sizeof(struct media_source), &source_kind, tables, ARRAYSIZE(tables));
}

struct media_source *media_source_of(void *iface)
{
	void *face = NULL;
	if (!iface || FAILED(((IUnknown *)iface)->lpVtbl->QueryInterface((IUnknown *)iface, &iid_source4, &face)))
		return NULL;
	if (*(const void *const **)face == source4_table.slots)
		return source_at(face);
	release(face);
	return NULL;
}

void media_source_drop(struct media_source *self)
{
	if (self)
		release(face_of(&self->base, 0));
}

/* ---- The class ---- */

static WCHAR *copy_text(const WCHAR *text)
{
	const SIZE_T size = (lstrlenW(text) + 1) * sizeof *text;
	WCHAR *const made = ALLOC(size);
	if (made)
		CopyMemory(made, text, size);
	return made;
}

static HRESULT give(struct media_source *self, HRESULT result, void **out)
{
	if (SUCCEEDED(result))
		*out = face_of(&self->base, 0);
	else
		media_source_drop(self);
	return result;
}

/* A file of the machine or of the package is opened by its path, everything else by its address. */
HRESULT media_source_from_uri(void *iface, void **out)
{
	uri_type *uri = iface;
	WCHAR path[MAX_PATH];
	HSTRING address = NULL;
	struct media_source *self = new_source();
	if (!self)
		return E_OUTOFMEMORY;
	HRESULT result = uri_file_path(uri, path);
	if (result == S_FALSE && SUCCEEDED(result = uri->lpVtbl->get_AbsoluteUri(uri, &address)))
		self->address = copy_text(WindowsGetStringRawBuffer(address, NULL));
	else if (result == S_OK)
		self->address = copy_text(path);
	WindowsDeleteString(address);
	reference(self->uri = (IUnknown *)uri);
	return give(self, SUCCEEDED(result) && !self->address ? E_OUTOFMEMORY : result, out);
}

HRESULT media_source_from_file(void *file, void **out)
{
	WCHAR path[MAX_PATH];
	struct media_source *self = new_source();
	if (!self)
		return E_OUTOFMEMORY;
	const HRESULT result = path_of_any(file, path);
	if (SUCCEEDED(result))
		self->address = copy_text(path);
	return give(self, SUCCEEDED(result) && !self->address ? E_OUTOFMEMORY : result, out);
}

HRESULT media_source_from_stream(void *stream, void **out)
{
	struct media_source *self = new_source();
	if (!self)
		return E_OUTOFMEMORY;
	return give(self, ((IUnknown *)stream)->lpVtbl->QueryInterface((IUnknown *)stream, &iid_random_stream,
		(void **)&self->stream), out);
}

static HRESULT made_from(HRESULT (*make_source)(void *, void **), void *from, void **out)
{
	if (!out)
		return E_POINTER;
	*out = NULL;
	return from ? make_source(from, out) : E_INVALIDARG;
}

static HRESULT WINAPI from_adaptive(void *iface, void *from, void **out) { return missing("MediaSource.CreateFromAdaptiveMediaSource"); }
static HRESULT WINAPI from_samples(void *iface, void *from, void **out) { return missing("MediaSource.CreateFromMediaStreamSource"); }
static HRESULT WINAPI from_mse(void *iface, void *from, void **out) { return missing("MediaSource.CreateFromMseStreamSource"); }
static HRESULT WINAPI from_foundation(void *iface, void *from, void **out) { return missing("MediaSource.CreateFromIMediaSource"); }
static HRESULT WINAPI from_file(void *iface, void *file, void **out) { return made_from(media_source_from_file, file, out); }
static HRESULT WINAPI from_stream(void *iface, void *stream, HSTRING type, void **out) { return made_from(media_source_from_stream, stream, out); }

/* IRandomAccessStreamReference.OpenReadAsync follows IInspectable. */
static HRESULT open_reference(void *from, void **out)
{
	void *operation = NULL, *stream = NULL;
	HRESULT result = ((HRESULT (WINAPI *)(void *, void **))method(from, 6))(from, &operation);
	if (SUCCEEDED(result))
		result = winrt_wait(operation, FALSE, &stream);
	if (SUCCEEDED(result))
		result = stream ? media_source_from_stream(stream, out) : E_FAIL;
	release(operation);
	release(stream);
	return result;
}

static HRESULT WINAPI from_reference(void *iface, void *from, HSTRING type, void **out) { return made_from(open_reference, from, out); }
static HRESULT WINAPI from_uri(void *iface, void *uri, void **out) { return made_from(media_source_from_uri, uri, out); }

TABLE(source_factory_table, 0, FACTORY);
TABLE(source_statics_table, 1, INSPECTABLE, (const void *)from_adaptive, (const void *)from_samples, (const void *)from_mse,
	(const void *)from_foundation, (const void *)from_file, (const void *)from_stream, (const void *)from_reference, (const void *)from_uri);
static const struct face_iid source_class_iids[] = {{&iid_factory, 0}, {&iid_source_statics, 1}, {NULL, 0}};
static const struct kind source_class_kind = {"MediaSource", L"Windows.Media.Core.MediaSource", source_class_iids, NULL};
struct object media_source_class = {{source_factory_table.slots, source_statics_table.slots}, &source_class_kind, 1};

/* ---- Films in parts, which a manifest lists ---- */

TABLE(result_table, 0, INSPECTABLE, (const void *)first_number, (const void *)no_object, (const void *)no_object);
TABLE(result2_table, 1, INSPECTABLE, (const void *)second_number);
static const struct face_iid result_iids[] = {{&iid_adaptive_result, 0}, {&iid_adaptive_result2, 1}, {NULL, 0}};
static const struct kind result_kind = {"AdaptiveMediaSourceCreationResult", L"Windows.Media.Streaming.Adaptive.AdaptiveMediaSourceCreationResult",
	result_iids, free_numbers};

static HRESULT refuse_manifest(void *from, void **out)
{
	static const void *const *const tables[] = {result_table.slots, result2_table.slots};
	union winrt_value value;
	if (!out)
		return E_POINTER;
	*out = NULL;
	if (!from)
		return E_INVALIDARG;
	if (!(value.object = make_numbers(&result_kind, tables, 2, UNSUPPORTED_MANIFEST, MF_E_UNSUPPORTED_BYTESTREAM_TYPE)))
		return E_OUTOFMEMORY;
	const HRESULT result = winrt_async_done(&iid_adaptive_operation, WINRT_RESULT_OBJECT, S_OK, &value, out);
	release(value.object);
	return result;
}

static HRESULT WINAPI adaptive_supported(void *iface, HSTRING type, boolean *out) { return answer_flag(out, FALSE); }
static HRESULT WINAPI adaptive_uri(void *iface, void *uri, void **out) { return refuse_manifest(uri, out); }
static HRESULT WINAPI adaptive_uri_with(void *iface, void *uri, void *client, void **out) { return refuse_manifest(uri, out); }
static HRESULT WINAPI adaptive_stream(void *iface, void *stream, void *uri, HSTRING type, void **out) { return refuse_manifest(stream, out); }
static HRESULT WINAPI adaptive_stream_with(void *iface, void *stream, void *uri, HSTRING type, void *client, void **out)
{
	return refuse_manifest(stream, out);
}

TABLE(adaptive_factory_table, 0, FACTORY);
TABLE(adaptive_statics_table, 1, INSPECTABLE, (const void *)adaptive_supported, (const void *)adaptive_uri, (const void *)adaptive_uri_with,
	(const void *)adaptive_stream, (const void *)adaptive_stream_with);
static const struct face_iid adaptive_iids[] = {{&iid_factory, 0}, {&iid_adaptive_statics, 1}, {NULL, 0}};
static const struct kind adaptive_kind = {"AdaptiveMediaSource", L"Windows.Media.Streaming.Adaptive.AdaptiveMediaSource", adaptive_iids, NULL};
struct object adaptive_source_class = {{adaptive_factory_table.slots, adaptive_statics_table.slots}, &adaptive_kind, 1};
