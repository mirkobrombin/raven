/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Windows.ApplicationModel.Resources.Core: the app's package resource index as maps, named resources and their candidates, chosen for a
 * context of qualifier values.
 *
 * - ResourceManager.Current is one manager for the process. Its MainResourceMap is the primary map of the app's resources.pri, and
 *   AllResourceMaps holds every map of it and of the files LoadPriFiles added, by name; UnloadPriFiles takes those away again.
 * - A ResourceMap is a map or a subtree of one: a NamedResource for each item under it, by its name below the subtree. GetValue resolves
 *   one of them for the default context and GetSubtree gives the map below a name.
 * - A NamedResource has a candidate for each qualifier set of its item. Resolve chooses the one that suits the context best, ResolveAll
 *   every one that suits it, the best first; a ResourceCandidate holds a string, a file of the package or embedded bytes, and its
 *   qualifiers tell how each of them matched.
 * - A ResourceContext holds a value for each qualifier in QualifierValues, an observable map, the languages as a list apart by
 *   semicolons. A new one starts from the process's values: the user's languages, the display's scale and the like, as
 *   SetGlobalQualifierValue overrides them. GetForCurrentView and the manager's DefaultContext are one context for the process, which
 *   global values change too; a value set to persist is kept for the process alone.
 */
#include "object.h"
#include "../raven-winrt/winrt.h"

static const IID iid_manager = {0xf744d97b, 0x9988, 0x44fb, {0xab, 0xd6, 0x53, 0x78, 0x84, 0x4c, 0xfa, 0x8b}};
static const IID iid_manager2 = {0x9d66fe6c, 0xa4d7, 0x4c23, {0x9e, 0x85, 0x67, 0x5f, 0x30, 0x4c, 0x25, 0x2d}};
static const IID iid_manager_statics = {0x1cc0fdfc, 0x69ee, 0x4e43, {0x99, 0x01, 0x47, 0xf1, 0x26, 0x87, 0xba, 0xf7}};
static const IID iid_map = {0x72284824, 0xdb8c, 0x42f8, {0xb0, 0x8c, 0x53, 0xff, 0x35, 0x7d, 0xad, 0x82}};
static const IID iid_named = {0x1c98c219, 0x0b13, 0x4240, {0x89, 0xa5, 0xd4, 0x95, 0xdc, 0x18, 0x9a, 0x00}};
static const IID iid_candidate = {0xaf5207d9, 0xc433, 0x4764, {0xb3, 0xfd, 0x8f, 0xa6, 0xbf, 0xbc, 0xba, 0xdc}};
static const IID iid_candidate2 = {0x69e5b468, 0xf6fc, 0x4013, {0xaa, 0xa2, 0xd5, 0x3f, 0x17, 0x57, 0xd3, 0xb5}};
static const IID iid_candidate3 = {0x08ae97f8, 0x517a, 0x4674, {0x95, 0x8c, 0x4a, 0x3c, 0x7c, 0xd2, 0xcc, 0x6b}};
static const IID iid_qualifier = {0x785da5b2, 0x4afd, 0x4376, {0xa8, 0x88, 0xc5, 0xf9, 0xa6, 0xb7, 0xa0, 0x5c}};
static const IID iid_context = {0x2fa22f4b, 0x707e, 0x4b27, {0xad, 0x0d, 0xd0, 0xd8, 0xcd, 0x46, 0x8f, 0xd2}};
static const IID iid_context_statics = {0x98be9d6c, 0x6338, 0x4b31, {0x99, 0xdf, 0xb2, 0xb4, 0x42, 0xf1, 0x71, 0x49}};
static const IID iid_context_statics2 = {0x41f752ef, 0x12af, 0x41b9, {0xab, 0x36, 0xb1, 0xeb, 0x4b, 0x51, 0x24, 0x60}};
static const IID iid_context_statics3 = {0x20cf492c, 0xaf0f, 0x450b, {0x9d, 0xa6, 0x10, 0x6d, 0xd0, 0xc2, 0x9a, 0x39}};
static const IID iid_context_statics4 = {0x22eb9ccd, 0xfb31, 0x4bfa, {0xb8, 0x6b, 0xdf, 0x9d, 0x9d, 0x7b, 0xdc, 0x39}};
/* rc(Windows.ApplicationModel.Resources.Core.ResourceCandidate;{af5207d9-c433-4764-b3fd-8fa6bfbcbadc}) is the candidate's signature. */
/* pinterface({bbe1fa4c-b0e3-4583-baef-1f1b2e483e56};<candidate>), and of IIterable and IIterator. */
static const IID iid_candidate_view = {0xe28e92f0, 0x9ffb, 0x5ea7, {0x9f, 0xc9, 0xa7, 0x3b, 0xda, 0x47, 0x18, 0x86}};
static const IID iid_candidate_iterable = {0xd89c9498, 0x8869, 0x57f8, {0xa8, 0x83, 0x9c, 0x2d, 0xfe, 0xec, 0xb6, 0xc6}};
static const IID iid_candidate_iterator = {0xe151bd8c, 0xa286, 0x57ab, {0xbc, 0xea, 0x79, 0xb7, 0xbc, 0x26, 0x87, 0xa1}};
/* IVectorView, IIterable and IIterator of rc(...ResourceQualifier;{785da5b2-4afd-4376-a888-c5f9a6b7a05c}). */
static const IID iid_qualifier_view = {0xb82c58dc, 0x1cc0, 0x53f0, {0xb0, 0xf4, 0x66, 0xef, 0x39, 0xa8, 0x1c, 0xd6}};
static const IID iid_qualifier_iterable = {0x2eee68e2, 0x687c, 0x5f7a, {0xa1, 0x4e, 0x58, 0x8c, 0x4d, 0x30, 0x89, 0xe1}};
static const IID iid_qualifier_iterator = {0xfedb74db, 0xe74f, 0x597a, {0xb9, 0xbf, 0x70, 0x4b, 0x0d, 0xad, 0xca, 0x38}};
/* IVectorView, IIterable and IIterator of rc(...NamedResource;{1c98c219-0b13-4240-89a5-d495dc189a00}). */
static const IID iid_named_view = {0x66c9da16, 0xd345, 0x5bdb, {0xb9, 0x53, 0xd8, 0x6d, 0xd9, 0xea, 0x84, 0x09}};
static const IID iid_named_iterable = {0xe80d3d9d, 0x96c9, 0x579e, {0x8e, 0x42, 0xd5, 0x50, 0x70, 0x0d, 0xe9, 0x25}};
static const IID iid_named_iterator = {0x0c5a605f, 0xa7f1, 0x5030, {0xa1, 0x79, 0x9f, 0xd3, 0x63, 0xca, 0xf3, 0xb5}};
/* IVectorView, IIterable and IIterator of rc(...ResourceMap;{72284824-db8c-42f8-b08c-53ff357dad82}). */
static const IID iid_map_view_list = {0xf2656ef5, 0xfc27, 0x5c24, {0xa8, 0xc2, 0x16, 0x97, 0xe0, 0xbe, 0x73, 0x6f}};
static const IID iid_map_iterable = {0x8bbe1154, 0x19aa, 0x53e7, {0x9d, 0x6e, 0xdc, 0x7d, 0x35, 0x85, 0x80, 0xf4}};
static const IID iid_map_iterator = {0x3dedcae6, 0xd048, 0x5eaa, {0xaf, 0xa2, 0xfb, 0x4a, 0x79, 0x70, 0xef, 0x68}};
/* IMapView<String, NamedResource>, IKeyValuePair<String, NamedResource>, and IIterable and IIterator of the pair. */
static const IID iid_named_map_view = {0x4825d6c4, 0x835a, 0x5da1, {0x9b, 0xdd, 0x12, 0xe9, 0x7e, 0x16, 0xfb, 0x7a}};
static const IID iid_named_pair = {0xbd4b0143, 0x3a22, 0x5ee2, {0x92, 0xed, 0x7b, 0xc3, 0xc1, 0x29, 0xe5, 0x2b}};
static const IID iid_named_pair_iterable = {0xbf16482e, 0x80ed, 0x51f0, {0xb9, 0xc9, 0x3a, 0x80, 0x4e, 0x2d, 0x64, 0x03}};
static const IID iid_named_pair_iterator = {0x7fdcc3d7, 0xe13e, 0x5f76, {0xaf, 0xc6, 0x07, 0x69, 0xc4, 0x08, 0x63, 0x99}};
/* The same of String and ResourceMap. */
static const IID iid_map_map_view = {0xd4349ade, 0x93b1, 0x5325, {0xba, 0x5c, 0x05, 0xf3, 0x5e, 0xef, 0xfc, 0x55}};
static const IID iid_map_pair = {0x159782ba, 0x798d, 0x5ae6, {0x85, 0xc7, 0xc7, 0xbb, 0x55, 0x1a, 0xae, 0x61}};
static const IID iid_map_pair_iterable = {0x9895431e, 0xa817, 0x5509, {0x91, 0xe6, 0xd9, 0x0a, 0x93, 0x3e, 0xd8, 0x30}};
static const IID iid_map_pair_iterator = {0x28cf8d5e, 0x69f6, 0x59f6, {0x98, 0x65, 0xbc, 0xa9, 0x7d, 0x59, 0xf7, 0x4f}};
/* pinterface({9fc2b0bb-e446-44e2-aa61-9cab8f636af2};{905a0fe1-bc53-11df-8c49-001e4fc686da}): IAsyncOperation<IRandomAccessStream>. */
static const IID iid_stream_operation = {0x430ecece, 0x1418, 0x5d19, {0x81, 0xb2, 0x5d, 0xdb, 0x38, 0x16, 0x03, 0xcc}};

#define NOT_IN_MAP ((HRESULT)0x80073b1f)
#define NOT_NAMED ((HRESULT)0x80073b17)
#define NAME_CAPACITY MAX_PATH
/* The text of a qualifier's value: the languages, apart by semicolons, are the longest. */
#define VALUE_CAPACITY (GLOBALIZATION_LANGUAGES * LOCALE_NAME_MAX_LENGTH)
/* The qualifiers a context holds values of; a custom qualifier has none until the app gives one. */
#define CONTEXT_QUALIFIERS (PRI_QUALIFIER_TYPES - 1)

enum candidate_kind { kind_string, kind_file, kind_embedded };

static const struct winrt_items_kind candidate_list = {&iid_candidate_view, &iid_candidate_iterable, &iid_candidate_iterator, FALSE, NULL};
static const struct winrt_items_kind qualifier_list = {&iid_qualifier_view, &iid_qualifier_iterable, &iid_qualifier_iterator, FALSE, NULL};
static const struct winrt_items_kind named_list = {&iid_named_view, &iid_named_iterable, &iid_named_iterator, FALSE, NULL};
static const struct winrt_items_kind map_list = {&iid_map_view_list, &iid_map_iterable, &iid_map_iterator, FALSE, NULL};

static struct map_types named_types = {&iid_named_map_view, &iid_named_pair_iterable, &iid_named_pair_iterator, &iid_named_pair,
	L"Windows.Foundation.Collections.IMapView`2<String, Windows.ApplicationModel.Resources.Core.NamedResource>",
	L"Windows.Foundation.Collections.IKeyValuePair`2<String, Windows.ApplicationModel.Resources.Core.NamedResource>",
	L"Windows.Foundation.Collections.IIterator`1<Windows.Foundation.Collections.IKeyValuePair`2<String, "
	L"Windows.ApplicationModel.Resources.Core.NamedResource>>"};
static struct map_types map_types_of_maps = {&iid_map_map_view, &iid_map_pair_iterable, &iid_map_pair_iterator, &iid_map_pair,
	L"Windows.ApplicationModel.Resources.Core.ResourceMapMapView",
	L"Windows.Foundation.Collections.IKeyValuePair`2<String, Windows.ApplicationModel.Resources.Core.ResourceMap>",
	L"Windows.Foundation.Collections.IIterator`1<Windows.Foundation.Collections.IKeyValuePair`2<String, "
	L"Windows.ApplicationModel.Resources.Core.ResourceMap>>"};
static INIT_ONCE types_once = INIT_ONCE_STATIC_INIT;

static BOOL CALLBACK init_types(INIT_ONCE *once, void *parameter, void **context)
{
	map_types_init(&named_types);
	map_types_init(&map_types_of_maps);
	return TRUE;
}

/* ---- the process's qualifier values ---- */

/* What SetGlobalQualifierValue set, and the files LoadPriFiles added, under one lock. */
static SRWLOCK state_lock = SRWLOCK_INIT;
static WCHAR global_values[PRI_QUALIFIER_TYPES][VALUE_CAPACITY];
static BOOL global_set[PRI_QUALIFIER_TYPES];
static struct resource_index **loaded;
static UINT32 loaded_count, loaded_capacity;

/* The value a new context starts with for a qualifier: the global one when set, the process's otherwise. */
static HRESULT starting_value(UINT32 type, WCHAR *out)
{
	struct pri_context *values = ALLOC(sizeof *values);
	if (!values)
		return E_OUTOFMEMORY;
	HRESULT result = pri_context_default(values);
	if (SUCCEEDED(result))
		pri_context_text(values, type, out, VALUE_CAPACITY);
	FREE(values);
	AcquireSRWLockShared(&state_lock);
	if (global_set[type])
		lstrcpyW(out, global_values[type]);
	ReleaseSRWLockShared(&state_lock);
	return result;
}

/* ---- contexts ---- */

struct context {
	struct object base;
	struct string_map *values;
};

/* The kind and tables of the objects of a namespace: Windows.ApplicationModel.Resources.Core here, and the Windows App SDK's
 * Microsoft.Windows.ApplicationModel.Resources in mrt.c, whose maps, candidates and contexts are these same objects with other faces. */
struct flavor {
	const struct kind *kind;
	const void *const *const *tables;
	size_t count;
};

struct flavors {
	struct flavor map, candidate, context;
};

static const struct flavors core_flavors;

static const struct kind context_kind;
static void destroy_context(struct object *base);

static struct context *context_of(void *iface) { return (struct context *)owner(iface); }

/* A context of ours behind any interface, or NULL. */
static struct context *own_context(void *iface)
{
	return iface && method(iface, 0) == (void *)object_query && owner(iface)->kind->destroy == destroy_context ? context_of(iface) : NULL;
}

static void destroy_context(struct object *base) { release(string_map_face(((struct context *)base)->values)); }

static HRESULT reset_value(struct context *self, UINT32 type)
{
	WCHAR value[VALUE_CAPACITY];
	const HRESULT result = starting_value(type, value);
	return SUCCEEDED(result) ? string_map_set(self->values, pri_qualifier_name(type), value) : result;
}

static HRESULT reset_all(struct context *self)
{
	HRESULT result = S_OK;
	for (UINT32 type = 0; type < CONTEXT_QUALIFIERS && SUCCEEDED(result); ++type)
		result = reset_value(self, type);
	return result;
}

static HRESULT context_new(BOOL fill, const struct flavor *flavor, struct context **out);

/* The values of a context for choosing candidates; a context of another component, or none, is the default one. */
static HRESULT context_values(struct context *self, struct pri_context *out)
{
	memset(out, 0, sizeof *out);
	HRESULT result = S_OK;
	for (UINT32 type = 0; type < PRI_QUALIFIER_TYPES && SUCCEEDED(result); ++type) {
		HSTRING value = NULL;
		if (FAILED(string_map_get(self->values, pri_qualifier_name(type), &value)))
			continue;
		UINT32 length = 0;
		const WCHAR *text = WindowsGetStringRawBuffer(value, &length);
		if (type == 0)
			result = pri_context_languages(out, text, (int)length);
		else {
			if (length >= LOCALE_NAME_MAX_LENGTH)
				length = LOCALE_NAME_MAX_LENGTH - 1;
			memcpy(out->values[type], text, (SIZE_T)length * sizeof(WCHAR));
			out->values[type][length] = 0;
		}
		WindowsDeleteString(value);
	}
	return result;
}

static HRESULT WINAPI context_qualifier_values(void *iface, void **out)
{
	if (!out)
		return E_POINTER;
	reference(*out = string_map_face(context_of(iface)->values));
	return S_OK;
}

static HRESULT WINAPI context_reset(void *iface) { return reset_all(context_of(iface)); }

static HRESULT reset_named(void *context, void *item)
{
	UINT32 length = 0;
	const WCHAR *name = WindowsGetStringRawBuffer(item, &length);
	const int type = pri_qualifier_type(name, (int)length);
	return type < 0 || type >= CONTEXT_QUALIFIERS ? E_INVALIDARG : reset_value(context, (UINT32)type);
}

static HRESULT WINAPI context_reset_values(void *iface, void *names) { return each_item(names, TRUE, reset_named, context_of(iface)); }

/* A qualifier's name and value, through IResourceQualifier, put in the context. */
static HRESULT match_qualifier(void *context, void *item)
{
	HSTRING name = NULL, value = NULL;
	HRESULT result = ((HRESULT (WINAPI *)(void *, HSTRING *))method(item, 6))(item, &name);
	if (SUCCEEDED(result))
		result = ((HRESULT (WINAPI *)(void *, HSTRING *))method(item, 7))(item, &value);
	if (SUCCEEDED(result))
		result = string_map_set(((struct context *)context)->values, WindowsGetStringRawBuffer(name, NULL), WindowsGetStringRawBuffer(value, NULL));
	WindowsDeleteString(name);
	WindowsDeleteString(value);
	return result;
}

static HRESULT WINAPI context_override(void *iface, void *qualifiers) { return each_item(qualifiers, FALSE, match_qualifier, context_of(iface)); }

static HRESULT copy_value(void *context, HSTRING key, HSTRING value)
{
	struct context *copy = context;
	return string_map_set(copy->values, WindowsGetStringRawBuffer(key, NULL), WindowsGetStringRawBuffer(value, NULL));
}

static HRESULT WINAPI context_clone(void *iface, void **out)
{
	struct context *copy;
	if (!out)
		return E_POINTER;
	*out = NULL;
	HRESULT result = context_new(FALSE, &core_flavors.context, &copy);
	if (FAILED(result))
		return result;
	result = string_map_each(context_of(iface)->values, copy_value, copy);
	if (FAILED(result)) {
		release(face_of(&copy->base, 0));
		return result;
	}
	*out = face_of(&copy->base, 0);
	return S_OK;
}

static HRESULT WINAPI context_languages(void *iface, void **out)
{
	HSTRING strings[GLOBALIZATION_LANGUAGES];
	struct pri_context *values = ALLOC(sizeof *values);
	if (!out)
		return E_POINTER;
	*out = NULL;
	if (!values)
		return E_OUTOFMEMORY;
	HRESULT result = context_values(context_of(iface), values);
	UINT32 count = 0;
	for (; SUCCEEDED(result) && count < values->language_count; ++count)
		result = WindowsCreateString(values->languages[count], (UINT32)lstrlenW(values->languages[count]), &strings[count]);
	if (SUCCEEDED(result))
		result = winrt_items(&string_list, (IInspectable **)strings, count, FALSE, out);
	while (count)
		WindowsDeleteString(strings[--count]);
	FREE(values);
	return result;
}

struct joined {
	WCHAR text[VALUE_CAPACITY];
	UINT32 used;
};

static HRESULT join_language(void *context, void *item)
{
	struct joined *list = context;
	UINT32 length = 0;
	const WCHAR *text = WindowsGetStringRawBuffer(item, &length);
	if (!length)
		return E_INVALIDARG;
	if (list->used + length + 2 > VALUE_CAPACITY)
		return E_INVALIDARG;
	if (list->used)
		list->text[list->used++] = L';';
	memcpy(list->text + list->used, text, (SIZE_T)length * sizeof(WCHAR));
	list->used += length;
	list->text[list->used] = 0;
	return S_OK;
}

static HRESULT WINAPI context_set_languages(void *iface, void *languages)
{
	void *iterable = NULL;
	struct joined *list = ALLOC(sizeof *list);
	if (!list)
		return E_OUTOFMEMORY;
	HRESULT result = languages ? ((IUnknown *)languages)->lpVtbl->QueryInterface(languages, string_list.iterable, &iterable) : E_INVALIDARG;
	if (SUCCEEDED(result))
		result = each_item(iterable, TRUE, join_language, list);
	if (SUCCEEDED(result) && !list->used)
		result = E_INVALIDARG;
	if (SUCCEEDED(result))
		result = string_map_set(context_of(iface)->values, pri_qualifier_name(0), list->text);
	release(iterable);
	FREE(list);
	return result;
}

TABLE(context_table, 0, INSPECTABLE, (const void *)context_qualifier_values, (const void *)context_reset, (const void *)context_reset_values,
	(const void *)context_override, (const void *)context_clone, (const void *)context_languages, (const void *)context_set_languages);
static const struct face_iid context_iids[] = {{&iid_context, 0}, {NULL, 0}};
static const struct kind context_kind = {"ResourceContext", L"Windows.ApplicationModel.Resources.Core.ResourceContext", context_iids,
	destroy_context};

/* A new context, with the values a new one starts with when filled. */
static HRESULT context_new(BOOL fill, const struct flavor *flavor, struct context **out)
{
	*out = NULL;
	struct context *self = make(sizeof *self, flavor->kind, flavor->tables, flavor->count);
	if (!self)
		return E_OUTOFMEMORY;
	HRESULT result = (self->values = string_map_make(TRUE)) ? S_OK : E_OUTOFMEMORY;
	if (SUCCEEDED(result) && fill)
		result = reset_all(self);
	if (FAILED(result)) {
		release(face_of(&self->base, 0));
		return result;
	}
	*out = self;
	return S_OK;
}

/* The context of the view, which the manager's DefaultContext is too, made once and kept. */
static INIT_ONCE view_once = INIT_ONCE_STATIC_INIT;
static struct context *view_context;
static HRESULT view_result;

static BOOL CALLBACK make_view_context(INIT_ONCE *once, void *parameter, void **context)
{
	view_result = context_new(TRUE, &core_flavors.context, &view_context);
	return TRUE;
}

static HRESULT view_context_of(struct context **out)
{
	InitOnceExecuteOnce(&view_once, make_view_context, NULL, NULL);
	*out = view_context;
	return view_result;
}

/* The values to choose by: those of a context of ours, or of the view's for any other or none. */
static HRESULT choosing_values(void *iface, struct pri_context *out)
{
	struct context *self = own_context(iface);
	if (iface && !self)
		return E_INVALIDARG;
	HRESULT result = self ? S_OK : view_context_of(&self);
	return SUCCEEDED(result) ? context_values(self, out) : result;
}

/* ---- qualifiers and candidates ---- */

struct qualifier {
	struct object base;
	struct pri_qualifier info;
};

static struct qualifier *qualifier_of(void *iface) { return (struct qualifier *)owner(iface); }
static void destroy_qualifier(struct object *base) {}

static HRESULT WINAPI qualifier_name(void *iface, HSTRING *out)
{
	return out ? winrt_string(pri_qualifier_name(qualifier_of(iface)->info.type), out) : E_POINTER;
}

static HRESULT WINAPI qualifier_value(void *iface, HSTRING *out) { return out ? winrt_string(qualifier_of(iface)->info.value, out) : E_POINTER; }
static HRESULT WINAPI qualifier_is_default(void *iface, boolean *out) { return answer_flag(out, (boolean)qualifier_of(iface)->info.is_default); }
static HRESULT WINAPI qualifier_is_match(void *iface, boolean *out) { return answer_flag(out, (boolean)qualifier_of(iface)->info.is_match); }

static HRESULT WINAPI qualifier_score(void *iface, double *out)
{
	if (!out)
		return E_POINTER;
	*out = qualifier_of(iface)->info.score;
	return S_OK;
}

TABLE(qualifier_table, 0, INSPECTABLE, (const void *)qualifier_name, (const void *)qualifier_value, (const void *)qualifier_is_default,
	(const void *)qualifier_is_match, (const void *)qualifier_score);
static const struct face_iid qualifier_iids[] = {{&iid_qualifier, 0}, {NULL, 0}};
static const struct kind qualifier_kind = {"ResourceQualifier", L"Windows.ApplicationModel.Resources.Core.ResourceQualifier", qualifier_iids,
	destroy_qualifier};

struct candidate {
	struct object base;
	struct resource_index *index;
	struct pri_item item;
	UINT32 number;
	struct pri_choice choice;
	/* The context it was weighed against, which its qualifiers are matched with. */
	struct pri_context context;
};

static struct candidate *candidate_of(void *iface) { return (struct candidate *)owner(iface); }
static void destroy_candidate(struct object *base) { resource_index_release(((struct candidate *)base)->index); }

static HRESULT WINAPI candidate_qualifiers(void *iface, void **out)
{
	static const void *const *const tables[] = {qualifier_table.slots};
	struct candidate *self = candidate_of(iface);
	IInspectable **items;
	if (!out)
		return E_POINTER;
	*out = NULL;
	const UINT32 count = self->choice.qualifier_count;
	if (!(items = ALLOC((count ? count : 1) * sizeof *items)))
		return E_OUTOFMEMORY;
	HRESULT result = S_OK;
	UINT32 made = 0;
	for (; made < count && SUCCEEDED(result); ++made) {
		struct qualifier *qualifier = make(sizeof *qualifier, &qualifier_kind, tables, 1);
		if (!qualifier) {
			result = E_OUTOFMEMORY;
			break;
		}
		items[made] = face_of(&qualifier->base, 0);
		result = pri_qualifier(self->index->pri, self->item, self->number, made, &self->context, &qualifier->info);
	}
	if (SUCCEEDED(result))
		result = winrt_items(&qualifier_list, items, count, FALSE, out);
	while (made)
		release(items[--made]);
	FREE(items);
	return result;
}

static HRESULT WINAPI candidate_is_match(void *iface, boolean *out) { return answer_flag(out, (boolean)candidate_of(iface)->choice.is_match); }

static HRESULT WINAPI candidate_is_match_as_default(void *iface, boolean *out)
{
	return answer_flag(out, (boolean)candidate_of(iface)->choice.is_match_as_default);
}

static HRESULT WINAPI candidate_is_default(void *iface, boolean *out) { return answer_flag(out, (boolean)candidate_of(iface)->choice.is_default); }

/* The full path of a file candidate: its value, relative to the folder of its index. */
static HRESULT candidate_path(struct candidate *self, WCHAR *path)
{
	HSTRING value = NULL;
	HRESULT result = pri_candidate_text(self->index->pri, self->item, self->number, &value);
	if (FAILED(result))
		return result;
	UINT32 length = 0;
	const WCHAR *text = WindowsGetStringRawBuffer(value, &length);
	const UINT32 folder = (UINT32)lstrlenW(self->index->folder);
	if (folder + length >= MAX_PATH)
		result = HRESULT_FROM_WIN32(ERROR_FILENAME_EXCED_RANGE);
	else {
		lstrcpyW(path, self->index->folder);
		for (UINT32 at = 0; at < length; ++at)
			path[folder + at] = text[at] == L'/' ? L'\\' : text[at];
		path[folder + length] = 0;
	}
	WindowsDeleteString(value);
	return result;
}

static HRESULT WINAPI candidate_string(void *iface, HSTRING *out)
{
	struct candidate *self = candidate_of(iface);
	WCHAR path[MAX_PATH];
	if (!out)
		return E_POINTER;
	*out = NULL;
	if (self->choice.kind != PRI_PATH)
		return pri_candidate_text(self->index->pri, self->item, self->number, out);
	const HRESULT result = candidate_path(self, path);
	return SUCCEEDED(result) ? winrt_string(path, out) : result;
}

static HRESULT WINAPI candidate_file(void *iface, void **out)
{
	struct candidate *self = candidate_of(iface);
	WCHAR path[MAX_PATH];
	union winrt_value value = {NULL};
	if (!out)
		return E_POINTER;
	*out = NULL;
	HRESULT result = self->choice.kind == PRI_PATH ? candidate_path(self, path) : TYPE_MISMATCH;
	if (SUCCEEDED(result))
		result = make_file(path, &value.object);
	return winrt_async_done(&iid_file_operation, WINRT_RESULT_OBJECT, result, SUCCEEDED(result) ? &value : NULL, out);
}

static HRESULT WINAPI candidate_qualifier_value(void *iface, HSTRING name, HSTRING *out)
{
	struct candidate *self = candidate_of(iface);
	struct pri_qualifier qualifier;
	if (!out)
		return E_POINTER;
	*out = NULL;
	UINT32 length = 0;
	const WCHAR *text = WindowsGetStringRawBuffer(name, &length);
	const int type = pri_qualifier_type(text, (int)length);
	if (type < 0)
		return E_INVALIDARG;
	for (UINT32 index = 0; index < self->choice.qualifier_count; ++index) {
		const HRESULT result = pri_qualifier(self->index->pri, self->item, self->number, index, &self->context, &qualifier);
		if (FAILED(result))
			return result;
		if (qualifier.type == (UINT32)type)
			return winrt_string(qualifier.value, out);
	}
	/* The candidate is not qualified by it. */
	return S_OK;
}

static HRESULT WINAPI candidate_stream(void *iface, void **out)
{
	struct candidate *self = candidate_of(iface);
	union winrt_value value = {NULL};
	WCHAR path[MAX_PATH];
	if (!out)
		return E_POINTER;
	*out = NULL;
	HRESULT result = S_OK;
	if (self->choice.kind == PRI_EMBEDDED) {
		const BYTE *bytes;
		UINT32 size;
		result = pri_candidate_bytes(self->index->pri, self->item, self->number, &bytes, &size);
		if (SUCCEEDED(result))
			result = winrt_memory_stream_of(bytes, size, &value.object);
	} else if (self->choice.kind == PRI_PATH) {
		result = candidate_path(self, path);
		HANDLE file = INVALID_HANDLE_VALUE;
		if (SUCCEEDED(result)) {
			file = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, 0, NULL);
			if (file == INVALID_HANDLE_VALUE)
				result = HRESULT_FROM_WIN32(GetLastError());
		}
		if (SUCCEEDED(result))
			result = winrt_file_stream(file, TRUE, FALSE, NULL, &value.object);
	} else
		result = TYPE_MISMATCH;
	return winrt_async_done(&iid_stream_operation, WINRT_RESULT_OBJECT, result, SUCCEEDED(result) ? &value : NULL, out);
}

static HRESULT WINAPI candidate_kind_of(void *iface, INT32 *out)
{
	if (!out)
		return E_POINTER;
	const enum pri_value_kind kind = candidate_of(iface)->choice.kind;
	*out = kind == PRI_PATH ? kind_file : kind == PRI_EMBEDDED ? kind_embedded : kind_string;
	return S_OK;
}

TABLE(candidate_table, 0, INSPECTABLE, (const void *)candidate_qualifiers, (const void *)candidate_is_match,
	(const void *)candidate_is_match_as_default, (const void *)candidate_is_default, (const void *)candidate_string,
	(const void *)candidate_file, (const void *)candidate_qualifier_value);
TABLE(candidate2_table, 1, INSPECTABLE, (const void *)candidate_stream);
TABLE(candidate3_table, 2, INSPECTABLE, (const void *)candidate_kind_of);
static const struct face_iid candidate_iids[] = {{&iid_candidate, 0}, {&iid_candidate2, 1}, {&iid_candidate3, 2}, {NULL, 0}};
static const struct kind candidate_kind = {"ResourceCandidate", L"Windows.ApplicationModel.Resources.Core.ResourceCandidate", candidate_iids,
	destroy_candidate};

/* A candidate of an item weighed against the values. */
static HRESULT candidate_new(struct resource_index *index, struct pri_item item, UINT32 number, const struct pri_context *values,
	const struct flavor *flavor, struct candidate **out)
{
	*out = NULL;
	struct candidate *self = make(sizeof *self, flavor->kind, flavor->tables, flavor->count);
	if (!self)
		return E_OUTOFMEMORY;
	resource_index_reference(self->index = index);
	self->item = item;
	self->number = number;
	self->context = *values;
	const HRESULT result = pri_candidate(index->pri, item, number, values, &self->choice);
	if (FAILED(result)) {
		release(face_of(&self->base, 0));
		return result;
	}
	*out = self;
	return S_OK;
}

/* The candidate of an item that suits the values best, through IResourceCandidate. */
static HRESULT resolve(struct resource_index *index, struct pri_item item, const struct pri_context *values, const struct flavor *flavor,
	void **out)
{
	struct candidate *best;
	UINT32 number;
	*out = NULL;
	HRESULT result = pri_resolve(index->pri, item, values, &number);
	if (SUCCEEDED(result))
		result = candidate_new(index, item, number, values, flavor, &best);
	if (SUCCEEDED(result))
		*out = face_of(&best->base, 0);
	return result;
}

/* Every candidate of an item, or only those that suit the values, the best first, as IVectorView<ResourceCandidate>. */
static HRESULT candidates(struct resource_index *index, struct pri_item item, const struct pri_context *values, BOOL suiting, void **out)
{
	const UINT32 count = pri_candidate_count(index->pri, item);
	struct candidate **list = ALLOC((count ? count : 1) * sizeof *list);
	IInspectable **items = ALLOC((count ? count : 1) * sizeof *items);
	HRESULT result = list && items ? S_OK : E_OUTOFMEMORY;
	UINT32 made = 0;
	for (UINT32 number = 0; number < count && SUCCEEDED(result); ++number) {
		struct candidate *candidate;
		if (FAILED(result = candidate_new(index, item, number, values, &core_flavors.candidate, &candidate)))
			break;
		if (suiting && candidate->choice.rank < 0) {
			release(face_of(&candidate->base, 0));
			continue;
		}
		/* Kept in order of rank, those of equal rank in the order of the index. */
		UINT32 at = made;
		while (suiting && at && list[at - 1]->choice.rank > candidate->choice.rank) {
			list[at] = list[at - 1];
			--at;
		}
		list[at] = candidate;
		++made;
	}
	for (UINT32 at = 0; at < made; ++at)
		items[at] = face_of(&list[at]->base, 0);
	if (SUCCEEDED(result))
		result = winrt_items(&candidate_list, items, made, FALSE, out);
	for (UINT32 at = 0; at < made; ++at)
		release(items[at]);
	FREE(list);
	FREE(items);
	return result;
}

/* ---- named resources ---- */

struct named {
	struct object base;
	struct resource_index *index;
	struct pri_item item;
};

static struct named *named_of(void *iface) { return (struct named *)owner(iface); }
static void destroy_named(struct object *base) { resource_index_release(((struct named *)base)->index); }

/* ms-resource://<map>/<path>, as a Uri. */
static HRESULT resource_uri(const WCHAR *map, const WCHAR *path, void **out)
{
	WCHAR text[NAME_CAPACITY * 2];
	*out = NULL;
	if (lstrlenW(map) + lstrlenW(path) + 16 >= (int)ARRAYSIZE(text))
		return E_INVALIDARG;
	wsprintfW(text, L"ms-resource://%s/%s", map, path);
	return uri_make(text, (UINT32)lstrlenW(text), out);
}

static HRESULT WINAPI named_uri(void *iface, void **out)
{
	struct named *self = named_of(iface);
	return out ? resource_uri(pri_map_name(self->index->pri, self->item.map), pri_item_name(self->index->pri, self->item), out) : E_POINTER;
}

/* The values of a context, or the view's, for a call of a named resource. */
static HRESULT named_call(void *context, struct pri_context **values)
{
	if (!(*values = ALLOC(sizeof **values)))
		return E_OUTOFMEMORY;
	const HRESULT result = choosing_values(context, *values);
	if (FAILED(result)) {
		FREE(*values);
		*values = NULL;
	}
	return result;
}

static HRESULT named_candidates(void *iface, void *context, BOOL suiting, void **out)
{
	struct named *self = named_of(iface);
	struct pri_context *values;
	if (!out)
		return E_POINTER;
	*out = NULL;
	HRESULT result = named_call(context, &values);
	if (SUCCEEDED(result))
		result = candidates(self->index, self->item, values, suiting, out);
	FREE(values);
	return result;
}

static HRESULT named_resolve(void *iface, void *context, void **out)
{
	struct named *self = named_of(iface);
	struct pri_context *values;
	if (!out)
		return E_POINTER;
	*out = NULL;
	HRESULT result = named_call(context, &values);
	if (SUCCEEDED(result))
		result = resolve(self->index, self->item, values, &core_flavors.candidate, out);
	FREE(values);
	return result;
}

static HRESULT WINAPI named_all(void *iface, void **out) { return named_candidates(iface, NULL, FALSE, out); }
static HRESULT WINAPI named_best(void *iface, void **out) { return named_resolve(iface, NULL, out); }
static HRESULT WINAPI named_best_for(void *iface, void *context, void **out) { return context ? named_resolve(iface, context, out) : E_INVALIDARG; }
static HRESULT WINAPI named_suiting(void *iface, void **out) { return named_candidates(iface, NULL, TRUE, out); }

static HRESULT WINAPI named_suiting_for(void *iface, void *context, void **out)
{
	return context ? named_candidates(iface, context, TRUE, out) : E_INVALIDARG;
}

TABLE(named_table, 0, INSPECTABLE, (const void *)named_uri, (const void *)named_all, (const void *)named_best, (const void *)named_best_for,
	(const void *)named_suiting, (const void *)named_suiting_for);
static const struct face_iid named_iids[] = {{&iid_named, 0}, {NULL, 0}};
static const struct kind named_kind = {"NamedResource", L"Windows.ApplicationModel.Resources.Core.NamedResource", named_iids, destroy_named};

static HRESULT named_new(struct resource_index *index, struct pri_item item, IInspectable **out)
{
	static const void *const *const tables[] = {named_table.slots};
	struct named *self = make(sizeof *self, &named_kind, tables, 1);
	*out = NULL;
	if (!self)
		return E_OUTOFMEMORY;
	resource_index_reference(self->index = index);
	self->item = item;
	*out = face_of(&self->base, 0);
	return S_OK;
}

/* ---- maps ---- */

/* A map of an index, or the subtree of it below a prefix: its items are those whose names start with the prefix and a slash. */
struct resource_map {
	struct object base;
	struct resource_index *index;
	UINT32 map;
	WCHAR prefix[NAME_CAPACITY];
	UINT32 prefix_length;
	const struct flavors *flavors;
};

static struct resource_map *map_of(void *iface) { return (struct resource_map *)owner(iface); }
static void destroy_map(struct object *base) { resource_index_release(((struct resource_map *)base)->index); }

/* The full name of a name below the map, into a NAME_CAPACITY buffer; leading slashes are left out. */
static HRESULT full_name(const struct resource_map *self, HSTRING name, WCHAR *out)
{
	UINT32 length = 0;
	const WCHAR *text = WindowsGetStringRawBuffer(name, &length);
	while (length && *text == L'/')
		++text, --length;
	if (!length || self->prefix_length + 1 + length >= NAME_CAPACITY)
		return E_INVALIDARG;
	UINT32 used = 0;
	if (self->prefix_length) {
		memcpy(out, self->prefix, (SIZE_T)self->prefix_length * sizeof(WCHAR));
		out[self->prefix_length] = L'/';
		used = self->prefix_length + 1;
	}
	memcpy(out + used, text, (SIZE_T)length * sizeof(WCHAR));
	out[used + length] = 0;
	return S_OK;
}

/* The name of an item below the map, or NULL when the item is not under it. */
static const WCHAR *name_below(const struct resource_map *self, const WCHAR *name)
{
	if (!self->prefix_length)
		return name;
	if (lstrlenW(name) <= (int)self->prefix_length || name[self->prefix_length] != L'/' ||
		CompareStringOrdinal(name, (int)self->prefix_length, self->prefix, (int)self->prefix_length, TRUE) != CSTR_EQUAL)
		return NULL;
	return name + self->prefix_length + 1;
}

static HRESULT find_below(const struct resource_map *self, HSTRING name, struct pri_item *item)
{
	WCHAR full[NAME_CAPACITY];
	const HRESULT result = full_name(self, name, full);
	return SUCCEEDED(result) ? pri_find(self->index->pri, self->map, full, -1, item) : result;
}

static HRESULT WINAPI map_uri(void *iface, void **out)
{
	struct resource_map *self = map_of(iface);
	return out ? resource_uri(pri_map_name(self->index->pri, self->map), self->prefix, out) : E_POINTER;
}

static HRESULT map_value(void *iface, HSTRING name, void *context, void **out)
{
	struct resource_map *self = map_of(iface);
	struct pri_context *values;
	struct pri_item item;
	if (!out)
		return E_POINTER;
	*out = NULL;
	HRESULT result = find_below(self, name, &item);
	if (SUCCEEDED(result))
		result = named_call(context, &values);
	if (SUCCEEDED(result)) {
		result = resolve(self->index, item, values, &self->flavors->candidate, out);
		FREE(values);
	}
	return result;
}

static HRESULT WINAPI map_get_value(void *iface, HSTRING name, void **out) { return map_value(iface, name, NULL, out); }

static HRESULT WINAPI map_get_value_for(void *iface, HSTRING name, void *context, void **out)
{
	return context ? map_value(iface, name, context, out) : E_INVALIDARG;
}

static HRESULT map_new(struct resource_index *index, UINT32 map, const WCHAR *prefix, const struct flavors *flavors,
	struct resource_map **out);

static HRESULT WINAPI map_subtree(void *iface, HSTRING name, void **out)
{
	struct resource_map *self = map_of(iface), *below;
	WCHAR prefix[NAME_CAPACITY];
	if (!out)
		return E_POINTER;
	*out = NULL;
	HRESULT result = full_name(self, name, prefix);
	if (FAILED(result))
		return result;
	UINT32 length = (UINT32)lstrlenW(prefix);
	while (length && prefix[length - 1] == L'/')
		prefix[--length] = 0;
	if (FAILED(result = map_new(self->index, self->map, prefix, self->flavors, &below)))
		return result;
	/* A subtree holds at least one item. */
	BOOL found = FALSE;
	for (UINT32 item = 0; item < pri_item_count(self->index->pri, self->map) && !found; ++item)
		found = name_below(below, pri_item_name(self->index->pri, (struct pri_item){self->map, item})) != NULL;
	if (!found) {
		release(face_of(&below->base, 0));
		return NOT_IN_MAP;
	}
	*out = face_of(&below->base, 0);
	return S_OK;
}

static HRESULT WINAPI map_lookup(void *iface, HSTRING key, void **out)
{
	struct resource_map *self = map_of(iface);
	struct pri_item item;
	if (!out)
		return E_POINTER;
	*out = NULL;
	const HRESULT result = find_below(self, key, &item);
	return SUCCEEDED(result) ? named_new(self->index, item, (IInspectable **)out) : result;
}

static HRESULT WINAPI map_size(void *iface, UINT32 *out)
{
	struct resource_map *self = map_of(iface);
	if (!out)
		return E_POINTER;
	*out = 0;
	for (UINT32 item = 0; item < pri_item_count(self->index->pri, self->map); ++item)
		if (name_below(self, pri_item_name(self->index->pri, (struct pri_item){self->map, item})))
			++*out;
	return S_OK;
}

static HRESULT WINAPI map_has_key(void *iface, HSTRING key, boolean *out)
{
	struct pri_item item;
	return answer_flag(out, SUCCEEDED(find_below(map_of(iface), key, &item)));
}

static HRESULT WINAPI map_split(void *iface, void **first, void **second)
{
	if (!first || !second)
		return E_POINTER;
	*first = *second = NULL;
	return S_OK;
}

/* The pairs of the map, each name below it with its named resource, as IIterator<IKeyValuePair<String, NamedResource>>. */
static HRESULT WINAPI map_first(void *iface, void **out)
{
	struct resource_map *self = map_of(iface);
	void *view = NULL, *iterable = NULL;
	if (!out)
		return E_POINTER;
	*out = NULL;
	InitOnceExecuteOnce(&types_once, init_types, NULL, NULL);
	const UINT32 count = pri_item_count(self->index->pri, self->map);
	struct entry *entries = ALLOC((count ? count : 1) * sizeof *entries);
	if (!entries)
		return E_OUTOFMEMORY;
	HRESULT result = S_OK;
	UINT32 made = 0;
	for (UINT32 item = 0; item < count && SUCCEEDED(result); ++item) {
		const struct pri_item at = {self->map, item};
		const WCHAR *name = name_below(self, pri_item_name(self->index->pri, at));
		if (!name)
			continue;
		if (SUCCEEDED(result = WindowsCreateString(name, (UINT32)lstrlenW(name), &entries[made].key)) &&
			FAILED(result = named_new(self->index, at, &entries[made].value)))
			WindowsDeleteString(entries[made].key);
		if (SUCCEEDED(result))
			++made;
	}
	if (SUCCEEDED(result))
		result = typed_map_view(&named_types, entries, made, &view);
	if (SUCCEEDED(result))
		result = ((IUnknown *)view)->lpVtbl->QueryInterface(view, &iid_named_pair_iterable, &iterable);
	if (SUCCEEDED(result))
		result = ((HRESULT (WINAPI *)(void *, void **))method(iterable, 6))(iterable, out);
	release(iterable);
	release(view);
	entries_free(entries, made);
	return result;
}

TABLE(map_table, 0, INSPECTABLE, (const void *)map_uri, (const void *)map_get_value, (const void *)map_get_value_for, (const void *)map_subtree);
TABLE(map_view_table, 1, INSPECTABLE, (const void *)map_lookup, (const void *)map_size, (const void *)map_has_key, (const void *)map_split);
TABLE(map_iterable_table, 2, INSPECTABLE, (const void *)map_first);
static const struct face_iid map_iids[] = {{&iid_map, 0}, {&iid_named_map_view, 1}, {&iid_named_pair_iterable, 2}, {NULL, 0}};
static const struct kind map_kind = {"ResourceMap", L"Windows.ApplicationModel.Resources.Core.ResourceMap", map_iids, destroy_map};

static const void *const *const core_map_tables[] = {map_table.slots, map_view_table.slots, map_iterable_table.slots};
static const void *const *const core_candidate_tables[] = {candidate_table.slots, candidate2_table.slots, candidate3_table.slots};
static const void *const *const core_context_tables[] = {context_table.slots};
static const struct flavors core_flavors = {{&map_kind, core_map_tables, ARRAYSIZE(core_map_tables)},
	{&candidate_kind, core_candidate_tables, ARRAYSIZE(core_candidate_tables)}, {&context_kind, core_context_tables, 1}};

static HRESULT map_new(struct resource_index *index, UINT32 map, const WCHAR *prefix, const struct flavors *flavors,
	struct resource_map **out)
{
	*out = NULL;
	if (lstrlenW(prefix) >= NAME_CAPACITY)
		return E_INVALIDARG;
	struct resource_map *self = make(sizeof *self, flavors->map.kind, flavors->map.tables, flavors->map.count);
	if (!self)
		return E_OUTOFMEMORY;
	resource_index_reference(self->index = index);
	self->map = map;
	self->flavors = flavors;
	lstrcpyW(self->prefix, prefix);
	self->prefix_length = (UINT32)lstrlenW(prefix);
	*out = self;
	return S_OK;
}

/* ---- the manager ---- */

/* The indexes the manager reads: the app's first, then those LoadPriFiles added, each with a reference the caller releases. */
static HRESULT indexes(struct resource_index ***out, UINT32 *count)
{
	struct resource_index *app;
	*out = NULL;
	*count = 0;
	HRESULT result = app_resource_index(&app);
	if (FAILED(result))
		return result;
	AcquireSRWLockShared(&state_lock);
	struct resource_index **list = ALLOC((loaded_count + 1) * sizeof *list);
	if (list) {
		resource_index_reference(list[0] = app);
		for (UINT32 at = 0; at < loaded_count; ++at)
			resource_index_reference(list[at + 1] = loaded[at]);
		*count = loaded_count + 1;
	}
	ReleaseSRWLockShared(&state_lock);
	*out = list;
	return list ? S_OK : E_OUTOFMEMORY;
}

static void indexes_free(struct resource_index **list, UINT32 count)
{
	while (count)
		resource_index_release(list[--count]);
	FREE(list);
}

static HRESULT WINAPI manager_main_map(void *iface, void **out)
{
	struct resource_index *app;
	struct resource_map *map;
	if (!out)
		return E_POINTER;
	*out = NULL;
	HRESULT result = app_resource_index(&app);
	if (SUCCEEDED(result))
		result = map_new(app, pri_primary_map(app->pri), L"", &core_flavors, &map);
	if (SUCCEEDED(result))
		*out = face_of(&map->base, 0);
	return result;
}

/* Every map of every index, by name, as IMapView<String, ResourceMap>; a name the app's index has already is not taken again. */
static HRESULT WINAPI manager_all_maps(void *iface, void **out)
{
	struct resource_index **list;
	UINT32 count, total = 0, made = 0;
	if (!out)
		return E_POINTER;
	*out = NULL;
	InitOnceExecuteOnce(&types_once, init_types, NULL, NULL);
	HRESULT result = indexes(&list, &count);
	if (FAILED(result))
		return result;
	for (UINT32 at = 0; at < count; ++at)
		total += pri_map_count(list[at]->pri);
	struct entry *entries = ALLOC((total ? total : 1) * sizeof *entries);
	if (!entries)
		result = E_OUTOFMEMORY;
	for (UINT32 at = 0; at < count && SUCCEEDED(result); ++at)
		for (UINT32 map = 0; map < pri_map_count(list[at]->pri) && SUCCEEDED(result); ++map) {
			const WCHAR *name = pri_map_name(list[at]->pri, map);
			BOOL taken = FALSE;
			for (UINT32 other = 0; other < made && !taken; ++other)
				taken = CompareStringOrdinal(WindowsGetStringRawBuffer(entries[other].key, NULL), -1, name, -1, TRUE) == CSTR_EQUAL;
			if (taken)
				continue;
			struct resource_map *made_map;
			if (FAILED(result = map_new(list[at], map, L"", &core_flavors, &made_map)))
				break;
			entries[made].value = face_of(&made_map->base, 0);
			if (FAILED(result = WindowsCreateString(name, (UINT32)lstrlenW(name), &entries[made].key))) {
				release(entries[made].value);
				break;
			}
			++made;
		}
	if (SUCCEEDED(result))
		result = typed_map_view(&map_types_of_maps, entries, made, out);
	if (entries)
		entries_free(entries, made);
	indexes_free(list, count);
	return result;
}

static HRESULT WINAPI manager_default_context(void *iface, void **out)
{
	struct context *context;
	if (!out)
		return E_POINTER;
	*out = NULL;
	const HRESULT result = view_context_of(&context);
	if (SUCCEEDED(result))
		reference(*out = face_of(&context->base, 0));
	return result;
}

static HRESULT load_file(void *context, void *item)
{
	WCHAR path[MAX_PATH];
	struct resource_index *index;
	HRESULT result = path_of_any(item, path);
	if (FAILED(result))
		return result;
	AcquireSRWLockShared(&state_lock);
	BOOL known = FALSE;
	for (UINT32 at = 0; at < loaded_count && !known; ++at)
		known = CompareStringOrdinal(loaded[at]->path, -1, path, -1, TRUE) == CSTR_EQUAL;
	ReleaseSRWLockShared(&state_lock);
	if (known)
		return S_OK;
	if (FAILED(result = resource_index_open(path, &index)))
		return result;
	AcquireSRWLockExclusive(&state_lock);
	if (loaded_count == loaded_capacity) {
		const UINT32 capacity = loaded_capacity ? loaded_capacity * 2 : 4;
		struct resource_index **grown = loaded ? HeapReAlloc(GetProcessHeap(), 0, loaded, capacity * sizeof *grown) : ALLOC(capacity * sizeof *grown);
		if (grown) {
			loaded = grown;
			loaded_capacity = capacity;
		} else
			result = E_OUTOFMEMORY;
	}
	if (SUCCEEDED(result))
		loaded[loaded_count++] = index;
	ReleaseSRWLockExclusive(&state_lock);
	if (FAILED(result))
		resource_index_release(index);
	return result;
}

static HRESULT unload_file(void *context, void *item)
{
	WCHAR path[MAX_PATH];
	struct resource_index *gone = NULL;
	const HRESULT result = path_of_any(item, path);
	if (FAILED(result))
		return result;
	AcquireSRWLockExclusive(&state_lock);
	for (UINT32 at = 0; at < loaded_count && !gone; ++at)
		if (CompareStringOrdinal(loaded[at]->path, -1, path, -1, TRUE) == CSTR_EQUAL) {
			gone = loaded[at];
			memmove(loaded + at, loaded + at + 1, (loaded_count - at - 1) * sizeof *loaded);
			--loaded_count;
		}
	ReleaseSRWLockExclusive(&state_lock);
	/* The maps and resources made of it hold it until they go. */
	resource_index_release(gone);
	return S_OK;
}

static HRESULT WINAPI manager_load(void *iface, void *files) { return each_item(files, FALSE, load_file, NULL); }
static HRESULT WINAPI manager_unload(void *iface, void *files) { return each_item(files, FALSE, unload_file, NULL); }

/* The layout a caller expects; any is answered with the index as it is. */
struct layout_info {
	UINT32 major, minor, subtrees, named_resources;
	INT32 checksum;
};

/* The maps of the indexes whose map is the package named, or whose primary map is for none. */
static BOOL package_map(struct resource_index *index, UINT32 map, HSTRING package)
{
	UINT32 length = 0;
	const WCHAR *name = WindowsGetStringRawBuffer(package, &length);
	return !length ? map == pri_primary_map(index->pri) : CompareStringOrdinal(pri_map_name(index->pri, map), -1, name, (int)length, TRUE) ==
		CSTR_EQUAL;
}

static HRESULT WINAPI manager_named_for_package(void *iface, HSTRING package, struct layout_info layout, void **out)
{
	struct resource_index **list;
	UINT32 count, made = 0, capacity = 0;
	IInspectable **items = NULL;
	if (!out)
		return E_POINTER;
	*out = NULL;
	HRESULT result = indexes(&list, &count);
	if (FAILED(result))
		return result;
	for (UINT32 at = 0; at < count; ++at)
		for (UINT32 map = 0; map < pri_map_count(list[at]->pri); ++map)
			if (package_map(list[at], map, package))
				capacity += pri_item_count(list[at]->pri, map);
	if (!(items = ALLOC((capacity ? capacity : 1) * sizeof *items)))
		result = E_OUTOFMEMORY;
	for (UINT32 at = 0; at < count && SUCCEEDED(result); ++at)
		for (UINT32 map = 0; map < pri_map_count(list[at]->pri) && SUCCEEDED(result); ++map)
			for (UINT32 item = 0; package_map(list[at], map, package) && item < pri_item_count(list[at]->pri, map) && SUCCEEDED(result); ++item)
				if (SUCCEEDED(result = named_new(list[at], (struct pri_item){map, item}, &items[made])))
					++made;
	if (SUCCEEDED(result))
		result = winrt_items(&named_list, items, made, FALSE, out);
	while (made)
		release(items[--made]);
	FREE(items);
	indexes_free(list, count);
	return result;
}

/* Every subtree of the package's maps: the map itself and each name an item's name has below it. */
static HRESULT WINAPI manager_subtrees_for_package(void *iface, HSTRING package, struct layout_info layout, void **out)
{
	struct resource_index **list;
	UINT32 count, made = 0, capacity = 0;
	IInspectable **items = NULL;
	if (!out)
		return E_POINTER;
	*out = NULL;
	HRESULT result = indexes(&list, &count);
	if (FAILED(result))
		return result;
	for (UINT32 at = 0; at < count; ++at)
		for (UINT32 map = 0; map < pri_map_count(list[at]->pri); ++map)
			if (package_map(list[at], map, package))
				capacity += 1 + pri_item_count(list[at]->pri, map);
	if (!(items = ALLOC((capacity ? capacity : 1) * sizeof *items)))
		result = E_OUTOFMEMORY;
	for (UINT32 at = 0; at < count && SUCCEEDED(result); ++at)
		for (UINT32 map = 0; map < pri_map_count(list[at]->pri) && SUCCEEDED(result); ++map) {
			if (!package_map(list[at], map, package))
				continue;
			const UINT32 first = made;
			struct resource_map *subtree;
			if (SUCCEEDED(result = map_new(list[at], map, L"", &core_flavors, &subtree)))
				items[made++] = face_of(&subtree->base, 0);
			for (UINT32 item = 0; item < pri_item_count(list[at]->pri, map) && SUCCEEDED(result); ++item) {
				const WCHAR *name = pri_item_name(list[at]->pri, (struct pri_item){map, item});
				const WCHAR *slash = name;
				while (*slash && *slash != L'/')
					++slash;
				if (!*slash || slash - name >= NAME_CAPACITY)
					continue;
				WCHAR prefix[NAME_CAPACITY];
				memcpy(prefix, name, (SIZE_T)(slash - name) * sizeof(WCHAR));
				prefix[slash - name] = 0;
				BOOL taken = FALSE;
				for (UINT32 other = first + 1; other < made && !taken; ++other)
					taken = CompareStringOrdinal(map_of(items[other])->prefix, -1, prefix, -1, TRUE) == CSTR_EQUAL;
				if (!taken && SUCCEEDED(result = map_new(list[at], map, prefix, &core_flavors, &subtree)))
					items[made++] = face_of(&subtree->base, 0);
			}
		}
	if (SUCCEEDED(result))
		result = winrt_items(&map_list, items, made, FALSE, out);
	while (made)
		release(items[--made]);
	FREE(items);
	indexes_free(list, count);
	return result;
}

TABLE(manager_table, 0, INSPECTABLE, (const void *)manager_main_map, (const void *)manager_all_maps, (const void *)manager_default_context,
	(const void *)manager_load, (const void *)manager_unload);
TABLE(manager2_table, 1, INSPECTABLE, (const void *)manager_named_for_package, (const void *)manager_subtrees_for_package);
static const struct face_iid manager_iids[] = {{&iid_manager, 0}, {&iid_manager2, 1}, {NULL, 0}};
/* The manager is one for the process. */
static const struct kind manager_kind = {"ResourceManager", L"Windows.ApplicationModel.Resources.Core.ResourceManager", manager_iids, NULL};
static struct object manager = {{manager_table.slots, manager2_table.slots}, &manager_kind, 1};

static HRESULT WINAPI manager_current(void *iface, void **out)
{
	struct resource_index *app;
	if (!out)
		return E_POINTER;
	*out = NULL;
	/* Without an index the app has no resources to manage. */
	const HRESULT result = app_resource_index(&app);
	if (SUCCEEDED(result))
		*out = face_of(&manager, 0);
	return result;
}

static HRESULT WINAPI manager_is_reference(void *iface, HSTRING text, boolean *out)
{
	UINT32 length = 0;
	const WCHAR *characters = WindowsGetStringRawBuffer(text, &length);
	return answer_flag(out, length >= 12 && CompareStringOrdinal(characters, 12, L"ms-resource:", 12, TRUE) == CSTR_EQUAL);
}

TABLE(manager_class_table, 0, FACTORY);
TABLE(manager_statics_table, 1, INSPECTABLE, (const void *)manager_current, (const void *)manager_is_reference);
static const struct face_iid manager_class_iids[] = {{&iid_factory, 0}, {&iid_manager_statics, 1}, {NULL, 0}};
static const struct kind manager_class_kind = {"ResourceManager", L"Windows.ApplicationModel.Resources.Core.ResourceManager",
	manager_class_iids, NULL};
struct object resource_manager_class = {{manager_class_table.slots, manager_statics_table.slots}, &manager_class_kind, 1};

/* ---- the context class ---- */

static HRESULT answer_context(struct context *context, HRESULT result, void **out)
{
	*out = SUCCEEDED(result) ? face_of(&context->base, 0) : NULL;
	return result;
}

static HRESULT WINAPI context_activate(void *iface, IInspectable **out)
{
	struct context *context;
	return out ? answer_context(context, context_new(TRUE, &core_flavors.context, &context), (void **)out) : E_POINTER;
}

static HRESULT WINAPI context_matching(void *iface, void *qualifiers, void **out)
{
	struct context *context;
	if (!out)
		return E_POINTER;
	*out = NULL;
	HRESULT result = context_new(TRUE, &core_flavors.context, &context);
	if (SUCCEEDED(result) && FAILED(result = each_item(qualifiers, FALSE, match_qualifier, context)))
		release(face_of(&context->base, 0));
	return answer_context(context, result, out);
}

static HRESULT WINAPI context_for_view(void *iface, void **out) { return manager_default_context(iface, out); }

static HRESULT WINAPI context_independent(void *iface, void **out)
{
	struct context *context;
	return out ? answer_context(context, context_new(TRUE, &core_flavors.context, &context), out) : E_POINTER;
}

static HRESULT set_global(HSTRING key, HSTRING value)
{
	struct context *view;
	UINT32 key_length = 0, value_length = 0;
	const WCHAR *name = WindowsGetStringRawBuffer(key, &key_length), *text = WindowsGetStringRawBuffer(value, &value_length);
	const int type = pri_qualifier_type(name, (int)key_length);
	if (type < 0 || value_length >= VALUE_CAPACITY)
		return E_INVALIDARG;
	AcquireSRWLockExclusive(&state_lock);
	memcpy(global_values[type], text, (SIZE_T)value_length * sizeof(WCHAR));
	global_values[type][value_length] = 0;
	global_set[type] = TRUE;
	ReleaseSRWLockExclusive(&state_lock);
	const HRESULT result = view_context_of(&view);
	return SUCCEEDED(result) ? string_map_set(view->values, pri_qualifier_name((UINT32)type), global_values[type]) : result;
}

static HRESULT WINAPI context_set_global(void *iface, HSTRING key, HSTRING value) { return set_global(key, value); }

static HRESULT WINAPI context_set_global_kept(void *iface, HSTRING key, HSTRING value, INT32 persistence) { return set_global(key, value); }

static HRESULT reset_global(UINT32 type)
{
	struct context *view;
	AcquireSRWLockExclusive(&state_lock);
	global_set[type] = FALSE;
	ReleaseSRWLockExclusive(&state_lock);
	const HRESULT result = view_context_of(&view);
	return SUCCEEDED(result) ? reset_value(view, type) : result;
}

static HRESULT WINAPI context_reset_globals(void *iface)
{
	HRESULT result = S_OK;
	for (UINT32 type = 0; type < PRI_QUALIFIER_TYPES && SUCCEEDED(result); ++type)
		result = type < CONTEXT_QUALIFIERS ? reset_global(type) : S_OK;
	return result;
}

static HRESULT reset_global_named(void *context, void *item)
{
	UINT32 length = 0;
	const WCHAR *name = WindowsGetStringRawBuffer(item, &length);
	const int type = pri_qualifier_type(name, (int)length);
	return type < 0 || type >= CONTEXT_QUALIFIERS ? E_INVALIDARG : reset_global((UINT32)type);
}

static HRESULT WINAPI context_reset_globals_named(void *iface, void *names) { return each_item(names, TRUE, reset_global_named, NULL); }
static HRESULT WINAPI context_for_ui(void *iface, void *ui_context, void **out) { return manager_default_context(iface, out); }

TABLE(context_class_table, 0, INSPECTABLE, (const void *)context_activate);
TABLE(context_statics_table, 1, INSPECTABLE, (const void *)context_matching);
TABLE(context_statics2_table, 2, INSPECTABLE, (const void *)context_for_view, (const void *)context_set_global, (const void *)context_reset_globals,
	(const void *)context_reset_globals_named, (const void *)context_independent);
TABLE(context_statics3_table, 3, INSPECTABLE, (const void *)context_set_global_kept);
TABLE(context_statics4_table, 4, INSPECTABLE, (const void *)context_for_ui);
static const struct face_iid context_class_iids[] = {{&iid_factory, 0}, {&iid_context_statics, 1}, {&iid_context_statics2, 2},
	{&iid_context_statics3, 3}, {&iid_context_statics4, 4}, {NULL, 0}};
static const struct kind context_class_kind = {"ResourceContext", L"Windows.ApplicationModel.Resources.Core.ResourceContext",
	context_class_iids, NULL};
struct object resource_context_class = {{context_class_table.slots, context_statics_table.slots, context_statics2_table.slots,
	context_statics3_table.slots, context_statics4_table.slots}, &context_class_kind, 1};

#include "mrt.c"
