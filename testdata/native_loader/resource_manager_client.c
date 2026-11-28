// Windows.ApplicationModel.Resources.Core as an app uses it, over the resources.pri beside the program that
// scripts/generate-pri-fixture.py writes, for a user who reads English (United States): the main map and its subtrees as maps of named
// resources, their candidates and qualifiers, contexts whose qualifier values the app changes and watches, global values, the files of
// the package for each scale and embedded data as streams. The exit code names the first check that failed.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <roapi.h>
#include <winstring.h>

typedef struct object object;
struct object {
	void **table;
};
#define CALL(self, place, type) ((type)(self)->table[place])

typedef ULONG (WINAPI *count_method)(object *);
typedef HRESULT (WINAPI *query_method)(object *, const GUID *, void **);
typedef HRESULT (WINAPI *get_method)(object *, object **);
typedef HRESULT (WINAPI *string_method)(object *, HSTRING *);
typedef HRESULT (WINAPI *flag_method)(object *, boolean *);
typedef HRESULT (WINAPI *size_method)(object *, UINT32 *);
typedef HRESULT (WINAPI *by_name_method)(object *, HSTRING, object **);
typedef HRESULT (WINAPI *by_name_for_method)(object *, HSTRING, object *, object **);
typedef HRESULT (WINAPI *name_flag_method)(object *, HSTRING, boolean *);
typedef HRESULT (WINAPI *at_method)(object *, UINT32, void **);
typedef HRESULT (WINAPI *for_method)(object *, object *, object **);
typedef HRESULT (WINAPI *give_method)(object *, object *);
typedef HRESULT (WINAPI *plain_method)(object *);
typedef HRESULT (WINAPI *lookup_method)(object *, HSTRING, HSTRING *);
typedef HRESULT (WINAPI *insert_method)(object *, HSTRING, HSTRING, boolean *);
typedef HRESULT (WINAPI *pair_method)(object *, HSTRING, HSTRING);
typedef HRESULT (WINAPI *add_method)(object *, object *, INT64 *);
typedef HRESULT (WINAPI *remove_method)(object *, INT64);
typedef HRESULT (WINAPI *number_method)(object *, INT32 *);
typedef HRESULT (WINAPI *score_method)(object *, double *);
typedef HRESULT (WINAPI *size64_method)(object *, UINT64 *);

struct layout {
	UINT32 major, minor, subtrees, named_resources;
	INT32 checksum;
};
typedef HRESULT (WINAPI *package_method)(object *, HSTRING, struct layout, object **);

static const GUID manager_statics_iid = {0x1cc0fdfc, 0x69ee, 0x4e43, {0x99, 0x01, 0x47, 0xf1, 0x26, 0x87, 0xba, 0xf7}};
static const GUID manager2_iid = {0x9d66fe6c, 0xa4d7, 0x4c23, {0x9e, 0x85, 0x67, 0x5f, 0x30, 0x4c, 0x25, 0x2d}};
static const GUID candidate2_iid = {0x69e5b468, 0xf6fc, 0x4013, {0xaa, 0xa2, 0xd5, 0x3f, 0x17, 0x57, 0xd3, 0xb5}};
static const GUID candidate3_iid = {0x08ae97f8, 0x517a, 0x4674, {0x95, 0x8c, 0x4a, 0x3c, 0x7c, 0xd2, 0xcc, 0x6b}};
static const GUID context_statics_iid = {0x98be9d6c, 0x6338, 0x4b31, {0x99, 0xdf, 0xb2, 0xb4, 0x42, 0xf1, 0x71, 0x49}};
static const GUID context_statics2_iid = {0x41f752ef, 0x12af, 0x41b9, {0xab, 0x36, 0xb1, 0xeb, 0x4b, 0x51, 0x24, 0x60}};
static const GUID activation_iid = {0x00000035, 0x0000, 0x0000, {0xc0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x46}};
static const GUID unknown_iid = {0x00000000, 0x0000, 0x0000, {0xc0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x46}};
// IMapView<String, NamedResource> and IIterable<IKeyValuePair<String, NamedResource>>.
static const GUID named_map_iid = {0x4825d6c4, 0x835a, 0x5da1, {0x9b, 0xdd, 0x12, 0xe9, 0x7e, 0x16, 0xfb, 0x7a}};
static const GUID named_pairs_iid = {0xbf16482e, 0x80ed, 0x51f0, {0xb9, 0xc9, 0x3a, 0x80, 0x4e, 0x2d, 0x64, 0x03}};
// IMap<String, String> and MapChangedEventHandler<String, String>.
static const GUID strings_iid = {0xf6d1f700, 0x49c2, 0x52ae, {0x81, 0x54, 0x82, 0x6f, 0x99, 0x08, 0x77, 0x3c}};
static const GUID changed_iid = {0xe2663f37, 0x2e1b, 0x500c, {0xad, 0x68, 0xc3, 0xed, 0x7a, 0x8f, 0x74, 0xc8}};
// IIterable<ResourceQualifier> and IStorageItem.
static const GUID qualifiers_iid = {0x2eee68e2, 0x687c, 0x5f7a, {0xa1, 0x4e, 0x58, 0x8c, 0x4d, 0x30, 0x89, 0xe1}};
static const GUID storage_item_iid = {0x4207a996, 0xca2f, 0x42f7, {0xbd, 0xe8, 0x8b, 0x10, 0x45, 0x7a, 0x7f, 0x30}};

struct reference {
	UINT32 flags, length, unused[2];
	const WCHAR *text;
};

/* A string the callee does not own, as the language projections pass them. */
static HSTRING text(struct reference *reference, const WCHAR *value)
{
	reference->flags = 1;
	reference->length = (UINT32)lstrlenW(value);
	reference->unused[0] = reference->unused[1] = 0;
	reference->text = value;
	return (HSTRING)reference;
}

static ULONG release(object *self) { return self ? CALL(self, 2, count_method)(self) : 0; }

static object *query(object *self, const GUID *iid)
{
	object *out = NULL;
	return self && SUCCEEDED(CALL(self, 0, query_method)(self, iid, (void **)&out)) ? out : NULL;
}

static object *factory(const WCHAR *name, const GUID *iid)
{
	struct reference class_name;
	object *out = NULL;
	return SUCCEEDED(RoGetActivationFactory(text(&class_name, name), iid, (void **)&out)) ? out : NULL;
}

static object *get(object *self, int place)
{
	object *out = NULL;
	return self && SUCCEEDED(CALL(self, place, get_method)(self, &out)) ? out : NULL;
}

static object *by_name(object *self, int place, const WCHAR *name)
{
	struct reference key;
	object *out = NULL;
	return self && SUCCEEDED(CALL(self, place, by_name_method)(self, text(&key, name), &out)) ? out : NULL;
}

static int is(HSTRING value, const WCHAR *expected)
{
	const int same = lstrcmpW(WindowsGetStringRawBuffer(value, NULL), expected) == 0;
	WindowsDeleteString(value);
	return same;
}

static int ends_with(HSTRING value, const WCHAR *expected)
{
	UINT32 length = 0;
	const WCHAR *characters = WindowsGetStringRawBuffer(value, &length);
	const UINT32 tail = (UINT32)lstrlenW(expected);
	const int same = length >= tail && lstrcmpiW(characters + length - tail, expected) == 0;
	WindowsDeleteString(value);
	return same;
}

static HSTRING string_of(object *self, int place)
{
	HSTRING out = NULL;
	return self && SUCCEEDED(CALL(self, place, string_method)(self, &out)) ? out : NULL;
}

static int flag(object *self, int place)
{
	boolean out = 2;
	return self && SUCCEEDED(CALL(self, place, flag_method)(self, &out)) ? out : -1;
}

static UINT32 size_of(object *self, int place)
{
	UINT32 out = 0xffffffff;
	return self && SUCCEEDED(CALL(self, place, size_method)(self, &out)) ? out : 0xffffffff;
}

static object *item_at(object *view, UINT32 index)
{
	object *out = NULL;
	return view && SUCCEEDED(CALL(view, 6, at_method)(view, index, (void **)&out)) ? out : NULL;
}

/* The value of a candidate as a string: IResourceCandidate.ValueAsString. */
static int value_is(object *candidate, const WCHAR *expected)
{
	const int same = candidate && is(string_of(candidate, 10), expected);
	release(candidate);
	return same;
}

static int set_value(object *values, const WCHAR *key, const WCHAR *value)
{
	struct reference key_text, value_text;
	boolean replaced;
	object *map = query(values, &strings_iid);
	const int done = map && SUCCEEDED(CALL(map, 10, insert_method)(map, text(&key_text, key), text(&value_text, value), &replaced));
	release(map);
	return done;
}

static int value_of(object *values, const WCHAR *key, const WCHAR *expected)
{
	struct reference key_text;
	HSTRING value = NULL;
	object *map = query(values, &strings_iid);
	const int same = map && SUCCEEDED(CALL(map, 6, lookup_method)(map, text(&key_text, key), &value)) && is(value, expected);
	release(map);
	return same;
}

/* A MapChangedEventHandler<String, String> that counts the changes and keeps the last one. */
struct watcher {
	void **table;
	LONG refs, changes;
	INT32 last_change;
	WCHAR last_key[32];
};

static int same_iid(const GUID *left, const GUID *right)
{
	const BYTE *a = (const BYTE *)left, *b = (const BYTE *)right;
	for (unsigned int at = 0; at < sizeof(GUID); ++at)
		if (a[at] != b[at])
			return 0;
	return 1;
}

static HRESULT WINAPI watcher_query(struct watcher *self, const GUID *iid, void **out)
{
	if (same_iid(iid, &unknown_iid) || same_iid(iid, &changed_iid)) {
		*out = self;
		InterlockedIncrement(&self->refs);
		return S_OK;
	}
	*out = NULL;
	return E_NOINTERFACE;
}

static ULONG WINAPI watcher_reference(struct watcher *self) { return (ULONG)InterlockedIncrement(&self->refs); }
static ULONG WINAPI watcher_release(struct watcher *self) { return (ULONG)InterlockedDecrement(&self->refs); }

static HRESULT WINAPI watcher_invoke(struct watcher *self, object *sender, object *args)
{
	HSTRING key = NULL;
	++self->changes;
	CALL(args, 6, number_method)(args, &self->last_change);
	CALL(args, 7, string_method)(args, &key);
	lstrcpynW(self->last_key, WindowsGetStringRawBuffer(key, NULL), 32);
	WindowsDeleteString(key);
	return S_OK;
}

static void *watcher_table[] = {watcher_query, watcher_reference, watcher_release, watcher_invoke};

static int write_file(const WCHAR *path, const char *content)
{
	HANDLE file = CreateFileW(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
	DWORD written = 0;
	if (file == INVALID_HANDLE_VALUE)
		return 0;
	const int done = WriteFile(file, content, (DWORD)lstrlenA(content), &written, NULL);
	CloseHandle(file);
	return done;
}

/* The size of the stream an IAsyncOperation<IRandomAccessStream> of a candidate gives. */
static UINT64 stream_size(object *candidate)
{
	object *second = query(candidate, &candidate2_iid);
	object *operation = get(second, 6), *stream = get(operation, 8);
	UINT64 size = 0xffffffffffffffffull;
	if (stream)
		CALL(stream, 6, size64_method)(stream, &size);
	release(stream);
	release(operation);
	release(second);
	return size;
}

static INT32 kind_of(object *candidate)
{
	object *third = query(candidate, &candidate3_iid);
	INT32 kind = -1;
	if (third)
		CALL(third, 6, number_method)(third, &kind);
	release(third);
	return kind;
}

int raven_entry(void)
{
	struct reference reference;
	WCHAR folder[MAX_PATH], path[MAX_PATH];
	DWORD length = GetModuleFileNameW(NULL, folder, MAX_PATH);
	while (length && folder[length - 1] != L'\\')
		--length;
	folder[length] = 0;
	lstrcpyW(path, folder);
	lstrcatW(path, L"Assets");
	CreateDirectoryW(path, NULL);
	lstrcatW(path, L"\\logo.scale-100.txt");
	if (!write_file(path, "one hundred"))
		return 1;
	lstrcpyW(path + lstrlenW(path) - lstrlenW(L"100.txt"), L"200.txt");
	if (!write_file(path, "two hundred and one"))
		return 1;
	if (RoInitialize(RO_INIT_MULTITHREADED) < 0)
		return 2;

	object *statics = factory(L"Windows.ApplicationModel.Resources.Core.ResourceManager", &manager_statics_iid);
	object *manager = get(statics, 6);
	if (!manager)
		return 3;
	boolean reference_flag = 0;
	if (FAILED(CALL(statics, 7, name_flag_method)(statics, text(&reference, L"ms-resource:///Resources/Greeting"), &reference_flag)) ||
		!reference_flag || FAILED(CALL(statics, 7, name_flag_method)(statics, text(&reference, L"Greeting"), &reference_flag)) || reference_flag)
		return 4;

	/* The main map, by full names, and its named resources. */
	object *main = get(manager, 6);
	if (!value_is(by_name(main, 7, L"Resources/Greeting"), L"Hello"))
		return 5;
	object *main_view = query(main, &named_map_iid);
	if (size_of(main_view, 7) != 8)
		return 6;
	boolean found = 0;
	if (FAILED(CALL(main_view, 8, name_flag_method)(main_view, text(&reference, L"Resources/Only"), &found)) || !found ||
		FAILED(CALL(main_view, 8, name_flag_method)(main_view, text(&reference, L"Resources/Nope"), &found)) || found)
		return 7;
	if (by_name(main, 7, L"Resources/Nope"))
		return 8;

	/* The subtree under Resources and what it names. */
	object *resources = by_name(main, 9, L"Resources");
	object *resources_view = query(resources, &named_map_iid);
	if (size_of(resources_view, 7) != 6 || by_name(main, 9, L"Nowhere"))
		return 9;
	object *greeting = by_name(resources_view, 6, L"Greeting");
	object *all = get(greeting, 7), *suiting = get(greeting, 10);
	if (size_of(all, 7) != 2 || size_of(suiting, 7) != 1 || !value_is(get(greeting, 8), L"Hello"))
		return 10;
	/* IUriRuntimeClass.RawUri of the named resource's Uri and of the subtree's. */
	object *uri = get(greeting, 6), *map_uri = get(resources, 6);
	if (!is(string_of(uri, 16), L"ms-resource://RavenTest/Resources/Greeting") || !is(string_of(map_uri, 16), L"ms-resource://RavenTest/Resources"))
		return 39;
	release(uri);
	release(map_uri);
	object *nested = by_name(resources, 9, L"Nested");
	if (!value_is(by_name(nested, 7, L"Deep"), L"deep value"))
		return 11;
	release(nested);
	object *pairs = query(resources, &named_pairs_iid), *iterator = get(pairs, 6);
	UINT32 walked = 0;
	int nested_seen = 0;
	boolean more = 0;
	if (!iterator || FAILED(CALL(iterator, 7, flag_method)(iterator, &more)))
		return 12;
	while (more) {
		object *pair = get(iterator, 6);
		HSTRING key = string_of(pair, 6);
		nested_seen |= lstrcmpW(WindowsGetStringRawBuffer(key, NULL), L"Nested/Deep") == 0;
		WindowsDeleteString(key);
		object *named = get(pair, 7);
		if (!named)
			return 12;
		release(named);
		release(pair);
		++walked;
		if (FAILED(CALL(iterator, 8, flag_method)(iterator, &more)))
			return 12;
	}
	if (walked != 6 || !nested_seen)
		return 12;

	/* A context the app changes, and watches as it changes. */
	object *context_statics = factory(L"Windows.ApplicationModel.Resources.Core.ResourceContext", &context_statics2_iid);
	object *context = get(context_statics, 10);
	object *values = get(context, 6);
	if (!values || !value_of(values, L"Contrast", L"standard") || !value_of(values, L"language", L"en-US"))
		return 13;
	struct watcher watcher = {watcher_table, 1, 0, -1, {0}};
	INT64 token = 0;
	if (FAILED(CALL(values, 6, add_method)(values, (object *)&watcher, &token)) || !set_value(values, L"Language", L"it-IT") ||
		watcher.changes != 1 || watcher.last_change != 3 || lstrcmpW(watcher.last_key, L"Language"))
		return 14;
	object *italian = NULL;
	if (FAILED(CALL(greeting, 9, for_method)(greeting, context, &italian)) || !italian)
		return 15;
	if (flag(italian, 7) != 1 || flag(italian, 8) != 0 || flag(italian, 9) != 0)
		return 16;
	object *qualifiers = get(italian, 6), *qualifier = item_at(qualifiers, 0);
	double score = 0;
	if (size_of(qualifiers, 7) != 1 || !is(string_of(qualifier, 6), L"Language") || !is(string_of(qualifier, 7), L"IT-IT") ||
		flag(qualifier, 9) != 1 || flag(qualifier, 8) != 0 || FAILED(CALL(qualifier, 10, score_method)(qualifier, &score)) || score != 1.0)
		return 17;
	HSTRING language = NULL;
	if (FAILED(CALL(italian, 12, lookup_method)(italian, text(&reference, L"Language"), &language)) || !is(language, L"IT-IT"))
		return 18;
	if (!value_is(italian, L"Ciao"))
		return 19;
	object *in_context = NULL;
	if (FAILED(CALL(resources, 8, by_name_for_method)(resources, text(&reference, L"Greeting"), context, &in_context)) ||
		!value_is(in_context, L"Ciao"))
		return 20;

	/* A language the index lacks: the one the app was written in, as a default. */
	if (!set_value(values, L"Language", L"de-DE") || watcher.changes != 2)
		return 21;
	object *fallback = NULL;
	if (FAILED(CALL(greeting, 9, for_method)(greeting, context, &fallback)) || flag(fallback, 7) != 0 || flag(fallback, 8) != 1 ||
		!value_is(fallback, L"Hello"))
		return 22;
	object *languages = get(context, 11);
	if (size_of(languages, 7) != 1)
		return 23;
	HSTRING first_language = NULL;
	if (FAILED(CALL(languages, 6, at_method)(languages, 0, (void **)&first_language)) || !is(first_language, L"de-DE"))
		return 23;

	/* A clone keeps its own values; languages set from a list; a reset back to the user's. */
	object *copy = get(context, 10), *copy_values = get(copy, 6);
	if (!value_of(copy_values, L"Language", L"de-DE") || !set_value(copy_values, L"Language", L"it-IT") ||
		!value_of(values, L"Language", L"de-DE"))
		return 24;
	object *copy_languages = get(copy, 11);
	if (FAILED(CALL(context, 12, give_method)(context, copy_languages)) || !value_of(values, L"Language", L"it-IT"))
		return 25;
	if (FAILED(CALL(context, 7, plain_method)(context)) || !value_of(values, L"Language", L"en-US") || watcher.changes < 4)
		return 26;
	if (FAILED(CALL(values, 7, remove_method)(values, token)))
		return 26;
	const LONG seen = watcher.changes;
	set_value(values, L"Theme", L"dark");
	if (watcher.changes != seen || watcher.refs != 1)
		return 26;

	/* A context matching a candidate's qualifiers. */
	object *matching_statics = factory(L"Windows.ApplicationModel.Resources.Core.ResourceContext", &context_statics_iid);
	object *qualifier_items = query(qualifiers, &qualifiers_iid), *matching = NULL;
	if (FAILED(CALL(matching_statics, 6, for_method)(matching_statics, qualifier_items, &matching)) || !matching)
		return 27;
	object *matched = NULL;
	if (FAILED(CALL(greeting, 9, for_method)(greeting, matching, &matched)) || !value_is(matched, L"Ciao"))
		return 27;

	/* The files of the package for each scale, as paths, files and streams. */
	object *logo = by_name(main, 7, L"Files/Assets/logo.txt");
	if (kind_of(logo) != 1 || !ends_with(string_of(logo, 10), L"\\Assets\\logo.scale-100.txt") || stream_size(logo) != 11)
		return 28;
	object *operation = get(logo, 11), *file = get(operation, 8), *item = query(file, &storage_item_iid);
	if (!item || !is(string_of(item, 11), L"logo.scale-100.txt"))
		return 29;
	if (!set_value(values, L"Scale", L"200"))
		return 30;
	object *large = NULL;
	if (FAILED(CALL(main, 8, by_name_for_method)(main, text(&reference, L"Files/Assets/logo.txt"), context, &large)) ||
		!ends_with(string_of(large, 10), L"\\Assets\\logo.scale-200.txt") || stream_size(large) != 19)
		return 30;
	object *blob = by_name(main, 7, L"Resources/Blob");
	HSTRING not_text = NULL;
	if (kind_of(blob) != 2 || stream_size(blob) != 5 || SUCCEEDED(CALL(blob, 10, string_method)(blob, &not_text)))
		return 31;

	/* Values set for the process, which the view's context and the manager's default take. */
	object *view = get(context_statics, 6), *default_context = get(manager, 8);
	if (!view || view != default_context)
		return 32;
	struct reference key_text, value_text;
	if (FAILED(CALL(context_statics, 7, pair_method)(context_statics, text(&key_text, L"Language"), text(&value_text, L"it-IT"))) ||
		!value_is(by_name(main, 7, L"Resources/Greeting"), L"Ciao"))
		return 33;
	object *fresh_factory = factory(L"Windows.ApplicationModel.Resources.Core.ResourceContext", &activation_iid), *fresh = get(fresh_factory, 6);
	object *fresh_values = get(fresh, 6);
	if (!value_of(fresh_values, L"Language", L"it-IT"))
		return 34;
	if (FAILED(CALL(context_statics, 8, plain_method)(context_statics)) || !value_is(by_name(main, 7, L"Resources/Greeting"), L"Hello"))
		return 35;

	/* Every map, named resource and subtree of the app's package. */
	object *maps = get(manager, 7);
	if (size_of(maps, 7) != 1 || FAILED(CALL(maps, 8, name_flag_method)(maps, text(&reference, L"RavenTest"), &found)) || !found)
		return 36;
	object *second = query(manager, &manager2_iid), *named_all = NULL, *subtrees = NULL;
	const struct layout layout = {1, 0, 0, 0, 0};
	if (FAILED(CALL(second, 6, package_method)(second, text(&reference, L""), layout, &named_all)) || size_of(named_all, 7) != 8 ||
		FAILED(CALL(second, 7, package_method)(second, text(&reference, L"RavenTest"), layout, &subtrees)) || size_of(subtrees, 7) != 4)
		return 37;

	/* Each object goes with its last reference. */
	release(subtrees);
	release(named_all);
	release(second);
	release(maps);
	release(fresh_values);
	release(fresh);
	release(fresh_factory);
	release(default_context);
	release(view);
	release(item);
	release(file);
	release(operation);
	release(matching);
	release(qualifier_items);
	release(matching_statics);
	release(copy_languages);
	release(copy_values);
	release(copy);
	release(languages);
	release(qualifier);
	release(qualifiers);
	release(values);
	release(iterator);
	release(pairs);
	release(suiting);
	release(all);
	release(resources_view);
	release(main_view);
	if (release(greeting) != 0 || release(resources) != 0 || release(context) != 0 || release(main) != 0)
		return 38;
	release(context_statics);
	release(manager);
	release(statics);
	return 0;
}
