/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Microsoft.Windows.ApplicationModel.Resources, the Windows App SDK's resource management, which Microsoft.UI.Xaml reads its resources
 * through: the same index, maps, candidates and contexts as Windows.ApplicationModel.Resources.Core in core.c, which includes this file,
 * with the interfaces of the newer namespace.
 *
 * - new ResourceManager() reads the app's resources.pri; ResourceManager(fileName) reads that file, a relative name beside the program.
 *   MainResourceMap is its primary map and CreateResourceContext a context of the process's values.
 * - A ResourceMap answers its values by name: GetValue fails for a name it does not hold and TryGetValue gives nothing, both for the
 *   default context or a given one; GetValueByIndex gives the name and value of its index-th resource; GetSubtree and TryGetSubtree the
 *   map below a name.
 * - A ResourceCandidate is the chosen value: a string, a file's full path or embedded bytes, and its qualifiers' values by name. */

static const IID iid_mrt_manager = {0xac2291ef, 0x81be, 0x5c99, {0xa0, 0xae, 0xbc, 0xee, 0x01, 0x80, 0xb8, 0xa8}};
static const IID iid_mrt_manager2 = {0x7ec10160, 0xa154, 0x5c42, {0x82, 0x68, 0x30, 0xe3, 0x06, 0xb1, 0xf5, 0x85}};
static const IID iid_mrt_manager_factory = {0xd6acf18f, 0x458a, 0x535b, {0xa5, 0xc4, 0xac, 0x2d, 0xc4, 0xe4, 0x90, 0x99}};
static const IID iid_mrt_map = {0x4abbd9bc, 0xdf4e, 0x5c7b, {0x81, 0x2c, 0x7e, 0x7b, 0xb0, 0xc2, 0x23, 0x77}};
static const IID iid_mrt_candidate = {0x6c54bc0c, 0xef1e, 0x57b8, {0xb4, 0x78, 0x34, 0xfe, 0xce, 0x73, 0x73, 0x56}};
static const IID iid_mrt_context = {0x96fb48dc, 0xf77d, 0x55ff, {0xaf, 0x12, 0x34, 0x86, 0x1e, 0x3d, 0x49, 0x39}};
static const IID iid_mrt_context2 = {0x7a3b1158, 0x798c, 0x5949, {0x96, 0x9d, 0x03, 0x51, 0x0b, 0x9c, 0xe6, 0xca}};
static const IID iid_mrt_known_names = {0xdd6cdedc, 0x559b, 0x50c8, {0xac, 0x53, 0x82, 0xfe, 0x21, 0xf9, 0x15, 0xf3}};
/* IKeyValuePair<String, rc(Microsoft.Windows.ApplicationModel.Resources.ResourceCandidate;{6c54bc0c-ef1e-57b8-b478-34fece737356})>. */
static const IID iid_mrt_candidate_pair = {0x6a46de21, 0x86a6, 0x536a, {0x93, 0x7b, 0x1e, 0xdf, 0xa3, 0xe1, 0x64, 0x74}};
/* IMap<String, String>, whose GetView is at the tenth place. */
static const IID iid_mrt_strings = {0xf6d1f700, 0x49c2, 0x52ae, {0x81, 0x54, 0x82, 0x6f, 0x99, 0x08, 0x77, 0x3c}};

static struct map_types mrt_candidate_types = {NULL, NULL, NULL, &iid_mrt_candidate_pair, NULL,
	L"Windows.Foundation.Collections.IKeyValuePair`2<String, Microsoft.Windows.ApplicationModel.Resources.ResourceCandidate>", NULL};
static INIT_ONCE mrt_types_once = INIT_ONCE_STATIC_INIT;

static BOOL CALLBACK init_mrt_types(INIT_ONCE *once, void *parameter, void **context)
{
	map_types_init(&mrt_candidate_types);
	return TRUE;
}

/* ---- candidates ---- */

/* The bytes of embedded data; a string or a file has none. */
static HRESULT WINAPI mrt_candidate_bytes(void *iface, UINT32 *count, BYTE **out)
{
	struct candidate *self = candidate_of(iface);
	const BYTE *bytes;
	UINT32 size;
	if (!count || !out)
		return E_POINTER;
	*count = 0;
	*out = NULL;
	if (self->choice.kind != PRI_EMBEDDED)
		return TYPE_MISMATCH;
	HRESULT result = pri_candidate_bytes(self->index->pri, self->item, self->number, &bytes, &size);
	if (FAILED(result))
		return result;
	if (!(*out = CoTaskMemAlloc(size ? size : 1)))
		return E_OUTOFMEMORY;
	memcpy(*out, bytes, size);
	*count = size;
	return S_OK;
}

/* Each qualifier of the candidate by name, as IMapView<String, String>. */
static HRESULT WINAPI mrt_candidate_qualifier_values(void *iface, void **out)
{
	struct candidate *self = candidate_of(iface);
	struct pri_qualifier info;
	void *strings = NULL;
	if (!out)
		return E_POINTER;
	*out = NULL;
	struct string_map *map = string_map_make(TRUE);
	if (!map)
		return E_OUTOFMEMORY;
	HRESULT result = S_OK;
	for (UINT32 at = 0; at < self->choice.qualifier_count && SUCCEEDED(result); ++at)
		if (SUCCEEDED(result = pri_qualifier(self->index->pri, self->item, self->number, at, &self->context, &info)))
			result = string_map_set(map, pri_qualifier_name(info.type), info.value);
	void *face = string_map_face(map);
	if (SUCCEEDED(result))
		result = ((IUnknown *)face)->lpVtbl->QueryInterface(face, &iid_mrt_strings, &strings);
	if (SUCCEEDED(result))
		result = ((HRESULT (WINAPI *)(void *, void **))method(strings, 9))(strings, out);
	release(strings);
	release(face);
	return result;
}

TABLE(mrt_candidate_table, 0, INSPECTABLE, (const void *)candidate_string, (const void *)mrt_candidate_bytes, (const void *)candidate_kind_of,
	(const void *)mrt_candidate_qualifier_values);
static const struct face_iid mrt_candidate_iids[] = {{&iid_mrt_candidate, 0}, {NULL, 0}};
static const struct kind mrt_candidate_kind = {"ResourceCandidate", L"Microsoft.Windows.ApplicationModel.Resources.ResourceCandidate",
	mrt_candidate_iids, destroy_candidate};

/* ---- maps ---- */

/* A name the map does not hold, or a context not of ours: the Try methods answer nothing for the first alone. */
static BOOL missing_resource(HRESULT result)
{
	return FAILED(result) && result != E_POINTER && result != E_OUTOFMEMORY && result != E_INVALIDARG;
}

static HRESULT WINAPI mrt_map_value(void *iface, HSTRING name, void **out) { return map_value(iface, name, NULL, out); }

static HRESULT WINAPI mrt_map_value_for(void *iface, HSTRING name, void *context, void **out)
{
	return context ? map_value(iface, name, context, out) : E_INVALIDARG;
}

static HRESULT WINAPI mrt_map_try_value(void *iface, HSTRING name, void **out)
{
	const HRESULT result = map_value(iface, name, NULL, out);
	return missing_resource(result) ? S_OK : result;
}

static HRESULT WINAPI mrt_map_try_value_for(void *iface, HSTRING name, void *context, void **out)
{
	const HRESULT result = mrt_map_value_for(iface, name, context, out);
	return missing_resource(result) ? S_OK : result;
}

static HRESULT WINAPI mrt_map_try_subtree(void *iface, HSTRING name, void **out)
{
	const HRESULT result = map_subtree(iface, name, out);
	return missing_resource(result) ? S_OK : result;
}

/* The index-th resource below the map, in the order of the index, with its value for the context, as IKeyValuePair<String, Candidate>. */
static HRESULT mrt_map_at(void *iface, UINT32 index, void *context, void **out)
{
	struct resource_map *self = map_of(iface);
	struct pri_context *values;
	struct entry entry = {NULL, NULL};
	if (!out)
		return E_POINTER;
	*out = NULL;
	InitOnceExecuteOnce(&mrt_types_once, init_mrt_types, NULL, NULL);
	for (UINT32 item = 0, seen = 0; item < pri_item_count(self->index->pri, self->map); ++item) {
		const struct pri_item at = {self->map, item};
		const WCHAR *name = name_below(self, pri_item_name(self->index->pri, at));
		if (!name || seen++ != index)
			continue;
		HRESULT result = named_call(context, &values);
		if (SUCCEEDED(result)) {
			result = resolve(self->index, at, values, &self->flavors->candidate, (void **)&entry.value);
			FREE(values);
		}
		if (SUCCEEDED(result) && SUCCEEDED(result = WindowsCreateString(name, (UINT32)lstrlenW(name), &entry.key)))
			result = typed_pair(&mrt_candidate_types, &entry, out);
		WindowsDeleteString(entry.key);
		release(entry.value);
		return result;
	}
	return E_BOUNDS;
}

static HRESULT WINAPI mrt_map_at_default(void *iface, UINT32 index, void **out) { return mrt_map_at(iface, index, NULL, out); }

static HRESULT WINAPI mrt_map_at_for(void *iface, UINT32 index, void *context, void **out)
{
	return context ? mrt_map_at(iface, index, context, out) : E_INVALIDARG;
}

TABLE(mrt_map_table, 0, INSPECTABLE, (const void *)map_size, (const void *)map_subtree, (const void *)mrt_map_try_subtree,
	(const void *)mrt_map_value, (const void *)mrt_map_value_for, (const void *)mrt_map_at_default, (const void *)mrt_map_at_for,
	(const void *)mrt_map_try_value, (const void *)mrt_map_try_value_for);
static const struct face_iid mrt_map_iids[] = {{&iid_mrt_map, 0}, {NULL, 0}};
static const struct kind mrt_map_kind = {"ResourceMap", L"Microsoft.Windows.ApplicationModel.Resources.ResourceMap", mrt_map_iids, destroy_map};

/* ---- contexts ---- */

TABLE(mrt_context_table, 0, INSPECTABLE, (const void *)context_qualifier_values);
TABLE(mrt_context2_table, 1, INSPECTABLE);
static const struct face_iid mrt_context_iids[] = {{&iid_mrt_context, 0}, {&iid_mrt_context2, 1}, {NULL, 0}};
static const struct kind mrt_context_kind = {"ResourceContext", L"Microsoft.Windows.ApplicationModel.Resources.ResourceContext",
	mrt_context_iids, destroy_context};

static const void *const *const mrt_map_tables[] = {mrt_map_table.slots};
static const void *const *const mrt_candidate_tables[] = {mrt_candidate_table.slots};
static const void *const *const mrt_context_tables[] = {mrt_context_table.slots, mrt_context2_table.slots};
static const struct flavors mrt_flavors = {{&mrt_map_kind, mrt_map_tables, 1}, {&mrt_candidate_kind, mrt_candidate_tables, 1},
	{&mrt_context_kind, mrt_context_tables, 2}};

/* ---- managers ---- */

struct mrt_manager {
	struct object base;
	struct resource_index *index;
};

static struct mrt_manager *mrt_manager_of(void *iface) { return (struct mrt_manager *)owner(iface); }
static void destroy_mrt_manager(struct object *base) { resource_index_release(((struct mrt_manager *)base)->index); }

static HRESULT WINAPI mrt_manager_main_map(void *iface, void **out)
{
	struct resource_index *index = mrt_manager_of(iface)->index;
	struct resource_map *map;
	if (!out)
		return E_POINTER;
	*out = NULL;
	const HRESULT result = map_new(index, pri_primary_map(index->pri), L"", &mrt_flavors, &map);
	if (SUCCEEDED(result))
		*out = face_of(&map->base, 0);
	return result;
}

static HRESULT WINAPI mrt_manager_context(void *iface, void **out)
{
	struct context *context;
	return out ? answer_context(context, context_new(TRUE, &mrt_flavors.context, &context), out) : E_POINTER;
}

TABLE(mrt_manager_table, 0, INSPECTABLE, (const void *)mrt_manager_main_map, (const void *)mrt_manager_context, (const void *)event_add,
	(const void *)event_remove);
TABLE(mrt_manager2_table, 1, INSPECTABLE);
static const struct face_iid mrt_manager_iids[] = {{&iid_mrt_manager, 0}, {&iid_mrt_manager2, 1}, {NULL, 0}};
static const struct kind mrt_manager_kind = {"ResourceManager", L"Microsoft.Windows.ApplicationModel.Resources.ResourceManager",
	mrt_manager_iids, destroy_mrt_manager};

static HRESULT mrt_manager_new(struct resource_index *index, void **out)
{
	static const void *const *const tables[] = {mrt_manager_table.slots, mrt_manager2_table.slots};
	struct mrt_manager *self = make(sizeof *self, &mrt_manager_kind, tables, ARRAYSIZE(tables));
	if (!self) {
		resource_index_release(index);
		return E_OUTOFMEMORY;
	}
	self->index = index;
	*out = face_of(&self->base, 0);
	return S_OK;
}

static HRESULT WINAPI mrt_manager_activate(void *iface, IInspectable **out)
{
	struct resource_index *app;
	if (!out)
		return E_POINTER;
	*out = NULL;
	HRESULT result = app_resource_index(&app);
	if (SUCCEEDED(result)) {
		resource_index_reference(app);
		result = mrt_manager_new(app, (void **)out);
	}
	return result;
}

/* A manager of the index in a file; a relative name is beside the program. */
static HRESULT WINAPI mrt_manager_of_file(void *iface, HSTRING name, void **out)
{
	struct resource_index *index;
	WCHAR path[MAX_PATH];
	UINT32 length = 0;
	if (!out)
		return E_POINTER;
	*out = NULL;
	const WCHAR *text = WindowsGetStringRawBuffer(name, &length);
	if (!length)
		return E_INVALIDARG;
	UINT32 used = 0;
	if (!(length >= 2 && text[1] == L':') && text[0] != L'\\' && text[0] != L'/') {
		used = GetModuleFileNameW(NULL, path, MAX_PATH);
		while (used && path[used - 1] != L'\\' && path[used - 1] != L'/')
			--used;
	}
	if (used + length >= MAX_PATH)
		return HRESULT_FROM_WIN32(ERROR_FILENAME_EXCED_RANGE);
	memcpy(path + used, text, (SIZE_T)length * sizeof(WCHAR));
	path[used + length] = 0;
	const HRESULT result = resource_index_open(path, &index);
	return SUCCEEDED(result) ? mrt_manager_new(index, out) : result;
}

TABLE(mrt_manager_class_table, 0, INSPECTABLE, (const void *)mrt_manager_activate);
TABLE(mrt_manager_factory_table, 1, INSPECTABLE, (const void *)mrt_manager_of_file);
static const struct face_iid mrt_manager_class_iids[] = {{&iid_factory, 0}, {&iid_mrt_manager_factory, 1}, {NULL, 0}};
static const struct kind mrt_manager_class_kind = {"ResourceManager", L"Microsoft.Windows.ApplicationModel.Resources.ResourceManager",
	mrt_manager_class_iids, NULL};
struct object mrt_manager_class = {{mrt_manager_class_table.slots, mrt_manager_factory_table.slots}, &mrt_manager_class_kind, 1};

/* ---- the qualifiers' names ---- */

#define KNOWN_NAME(name) \
	static HRESULT WINAPI known_##name(void *iface, HSTRING *out) { return out ? winrt_string(L## #name, out) : E_POINTER; }
KNOWN_NAME(Contrast)
KNOWN_NAME(Custom)
KNOWN_NAME(DeviceFamily)
KNOWN_NAME(HomeRegion)
KNOWN_NAME(Language)
KNOWN_NAME(LayoutDirection)
KNOWN_NAME(Scale)
KNOWN_NAME(TargetSize)
KNOWN_NAME(Theme)

TABLE(mrt_known_class_table, 0, FACTORY);
TABLE(mrt_known_statics_table, 1, INSPECTABLE, (const void *)known_Contrast, (const void *)known_Custom, (const void *)known_DeviceFamily,
	(const void *)known_HomeRegion, (const void *)known_Language, (const void *)known_LayoutDirection, (const void *)known_Scale,
	(const void *)known_TargetSize, (const void *)known_Theme);
static const struct face_iid mrt_known_class_iids[] = {{&iid_factory, 0}, {&iid_mrt_known_names, 1}, {NULL, 0}};
static const struct kind mrt_known_class_kind = {"KnownResourceQualifierName",
	L"Microsoft.Windows.ApplicationModel.Resources.KnownResourceQualifierName", mrt_known_class_iids, NULL};
struct object mrt_known_names_class = {{mrt_known_class_table.slots, mrt_known_statics_table.slots}, &mrt_known_class_kind, 1};
