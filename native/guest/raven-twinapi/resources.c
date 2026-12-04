/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Windows.ApplicationModel.Resources.ResourceLoader: the strings of the app's package resource index, chosen for the user's languages.
 *
 * - The index is resources.pri in the package's folder, or beside the program for a process that runs from no package. It is opened
 *   once, as the first loader is made, and kept for the process; without it no loader can be made (ERROR_MRM_MAP_NOT_FOUND).
 * - A loader reads the resources under a subtree of the primary map: Resources, or the name it was made with, which may have slashes in
 *   it ("ClassLibrary/Resources"). GetString takes a name under that subtree, or from the root of the map when it starts with a slash; a
 *   name the index does not hold gives an empty string.
 * - GetStringForUri and GetStringForReference take an ms-resource URI: ms-resource:///Resources/Name from the root of the primary map,
 *   ms-resource://<map>/Resources/Name from the root of the map named, and ms-resource:Name under Resources. A name the index does not
 *   hold is ERROR_MRM_NAMED_RESOURCE_NOT_FOUND.
 * - GetForCurrentView, GetForViewIndependentUse and GetForUIContext give a loader for whichever view; GetDefaultPriPath the path of the
 *   index of the running package.
 */
#include "object.h"
#include "../raven-winrt/winrt.h"
#include <appmodel.h>

/* The longest full name of a package, without its terminating null, as the Windows SDK sets it. */
#ifndef PACKAGE_FULL_NAME_MAX_LENGTH
#define PACKAGE_FULL_NAME_MAX_LENGTH 127
#endif
#ifndef APPMODEL_ERROR_NO_PACKAGE
#define APPMODEL_ERROR_NO_PACKAGE 15700L
#endif

static const IID iid_loader = {0x08524908, 0x16ef, 0x45ad, {0xa6, 0x02, 0x29, 0x36, 0x37, 0xd7, 0xe6, 0x1a}};
static const IID iid_loader2 = {0x10eb6ec6, 0x8138, 0x48c1, {0xbc, 0x65, 0xe1, 0xf1, 0x42, 0x07, 0x36, 0x7c}};
static const IID iid_loader_factory = {0xc33a3603, 0x69dc, 0x4285, {0xa0, 0x77, 0xd5, 0xc0, 0xe4, 0x7c, 0xcb, 0xe8}};
static const IID iid_loader_statics = {0xbf777ce1, 0x19c8, 0x49c2, {0x95, 0x3c, 0x47, 0xe9, 0x22, 0x7b, 0x33, 0x4e}};
static const IID iid_loader_statics2 = {0x0cc04141, 0x6466, 0x4989, {0x94, 0x94, 0x0b, 0x82, 0xdf, 0xc5, 0x3f, 0x1f}};
static const IID iid_loader_statics3 = {0x64609dfb, 0x64ac, 0x491b, {0x81, 0x00, 0x0e, 0x55, 0x8d, 0x61, 0xc1, 0xd0}};
static const IID iid_loader_statics4 = {0x9fb36c32, 0x6c8c, 0x4316, {0x96, 0x2e, 0x90, 0x95, 0x39, 0xb5, 0xc2, 0x59}};

#define NOT_IN_MAP ((HRESULT)0x80073b1f)
#define NOT_NAMED ((HRESULT)0x80073b17)
/* The longest full name of a resource. */
#define NAME_CAPACITY MAX_PATH

typedef __x_ABI_CWindows_CFoundation_CIUriRuntimeClass uri_type;

/* The path of the running package's index, or of the one beside the program. */
static HRESULT index_path(WCHAR *path)
{
	UINT32 size = MAX_PATH;
	const LONG error = GetCurrentPackagePath(&size, path);
	if (error == APPMODEL_ERROR_NO_PACKAGE) {
		const DWORD length = GetModuleFileNameW(NULL, path, MAX_PATH);
		if (!length || length >= MAX_PATH)
			return HRESULT_FROM_WIN32(ERROR_FILENAME_EXCED_RANGE);
		WCHAR *slash = path + length;
		while (slash > path && slash[-1] != L'\\' && slash[-1] != L'/')
			--slash;
		*slash = 0;
	} else if (error)
		return HRESULT_FROM_WIN32(error);
	else if (size && path[lstrlenW(path) - 1] != L'\\')
		lstrcatW(path, L"\\");
	if (lstrlenW(path) + lstrlenW(L"resources.pri") >= MAX_PATH)
		return HRESULT_FROM_WIN32(ERROR_FILENAME_EXCED_RANGE);
	lstrcatW(path, L"resources.pri");
	return S_OK;
}

HRESULT resource_index_open(const WCHAR *path, struct resource_index **out)
{
	*out = NULL;
	const int length = lstrlenW(path);
	if (length >= MAX_PATH)
		return HRESULT_FROM_WIN32(ERROR_FILENAME_EXCED_RANGE);
	struct resource_index *self = ALLOC(sizeof *self);
	if (!self)
		return E_OUTOFMEMORY;
	self->refs = 1;
	lstrcpyW(self->path, path);
	lstrcpyW(self->folder, path);
	WCHAR *slash = self->folder + length;
	while (slash > self->folder && slash[-1] != L'\\' && slash[-1] != L'/')
		--slash;
	*slash = 0;
	HRESULT result = pri_open(path, &self->pri);
	if (FAILED(result)) {
		FREE(self);
		return result;
	}
	*out = self;
	return S_OK;
}

void resource_index_reference(struct resource_index *index) { InterlockedIncrement(&index->refs); }

void resource_index_release(struct resource_index *index)
{
	if (index && !InterlockedDecrement(&index->refs)) {
		pri_free(index->pri);
		FREE(index);
	}
}

static INIT_ONCE index_once = INIT_ONCE_STATIC_INIT;
static struct resource_index *app_index;
static HRESULT index_result;

static BOOL CALLBACK open_index(INIT_ONCE *once, void *parameter, void **context)
{
	WCHAR path[MAX_PATH];
	index_result = index_path(path);
	if (SUCCEEDED(index_result))
		index_result = resource_index_open(path, &app_index);
	if (index_result == HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND) || index_result == HRESULT_FROM_WIN32(ERROR_PATH_NOT_FOUND))
		index_result = NOT_IN_MAP;
	if (FAILED(index_result))
		trace("ResourceLoader: no resources.pri for the app", "");
	return TRUE;
}

HRESULT app_resource_index(struct resource_index **out)
{
	InitOnceExecuteOnce(&index_once, open_index, NULL, NULL);
	*out = app_index;
	return index_result;
}

/* The index in a file; a relative name is beside the program. */
HRESULT resource_index_open_named(HSTRING name, struct resource_index **out)
{
	WCHAR path[MAX_PATH];
	UINT32 length = 0;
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
	return resource_index_open(path, out);
}

/* A string of an index, the app's for none, by its full name in a map, for the user's languages and the display the program runs on. */
static HRESULT index_string(struct resource_index *index, const WCHAR *map, const WCHAR *name, HSTRING *out)
{
	struct pri_context context;
	HRESULT result = index ? S_OK : app_resource_index(&index);
	if (SUCCEEDED(result))
		result = pri_context_default(&context);
	if (SUCCEEDED(result))
		result = pri_string(index->pri, map, name, &context, out);
	return result;
}

struct loader {
	struct object base;
	struct resource_index *index;
	WCHAR scope[NAME_CAPACITY];
};

static struct loader *loader_of(void *iface) { return (struct loader *)owner(iface); }

/* A name under the loader's subtree, or from the root of the map when it starts with a slash. */
static HRESULT WINAPI loader_string(void *iface, HSTRING resource, HSTRING *out)
{
	if (!out)
		return E_POINTER;
	*out = NULL;
	UINT32 length = 0;
	const WCHAR *text = WindowsGetStringRawBuffer(resource, &length);
	if (!length)
		return E_INVALIDARG;
	const WCHAR *scope = loader_of(iface)->scope;
	WCHAR name[NAME_CAPACITY];
	if (*text == L'/') {
		while (length && *text == L'/')
			++text, --length;
		if (length >= NAME_CAPACITY)
			return E_INVALIDARG;
		memcpy(name, text, length * sizeof(WCHAR));
		name[length] = 0;
	} else {
		const UINT32 used = (UINT32)lstrlenW(scope);
		if (used + 1 + length >= NAME_CAPACITY)
			return E_INVALIDARG;
		memcpy(name, scope, used * sizeof(WCHAR));
		name[used] = L'/';
		memcpy(name + used + 1, text, length * sizeof(WCHAR));
		name[used + 1 + length] = 0;
	}
	const HRESULT result = index_string(loader_of(iface)->index, NULL, name, out);
	return result == NOT_NAMED ? S_OK : result;
}

static int hex_digit(WCHAR character)
{
	if (character >= L'0' && character <= L'9')
		return character - L'0';
	if (character >= L'a' && character <= L'f')
		return character - L'a' + 10;
	if (character >= L'A' && character <= L'F')
		return character - L'A' + 10;
	return -1;
}

/* The resource an ms-resource URI names: the map is its host, and its path, escapes undone, is from the root of the map when it starts
 * with a slash and under Resources when it does not. */
static HRESULT uri_string(struct resource_index *index, uri_type *uri, HSTRING *out)
{
	if (!out)
		return E_POINTER;
	*out = NULL;
	if (!uri)
		return E_INVALIDARG;
	HSTRING scheme = NULL, host = NULL, path = NULL;
	HRESULT result = uri->lpVtbl->get_SchemeName(uri, &scheme);
	if (SUCCEEDED(result))
		result = uri->lpVtbl->get_Host(uri, &host);
	if (SUCCEEDED(result))
		result = uri->lpVtbl->get_Path(uri, &path);
	if (SUCCEEDED(result) && CompareStringOrdinal(WindowsGetStringRawBuffer(scheme, NULL), -1, L"ms-resource", -1, TRUE) != CSTR_EQUAL)
		result = E_INVALIDARG;
	char bytes[NAME_CAPACITY * 3];
	WCHAR name[NAME_CAPACITY];
	if (SUCCEEDED(result)) {
		UINT32 length = 0, count = 0;
		const WCHAR *text = WindowsGetStringRawBuffer(path, &length);
		const BOOL rooted = length && *text == L'/';
		while (length && *text == L'/')
			++text, --length;
		/* Escapes are bytes of UTF-8, and so is the rest once written out. */
		for (UINT32 at = 0; at < length && SUCCEEDED(result); ++at) {
			int high, low;
			if (count + 3 >= sizeof bytes)
				result = E_INVALIDARG;
			else if (text[at] == L'%' && at + 2 < length && (high = hex_digit(text[at + 1])) >= 0 && (low = hex_digit(text[at + 2])) >= 0) {
				bytes[count++] = (char)(high << 4 | low);
				at += 2;
			} else
				count += (UINT32)WideCharToMultiByte(CP_UTF8, 0, &text[at], 1, bytes + count, 3, NULL, NULL);
		}
		const WCHAR *prefix = rooted ? L"" : L"Resources/";
		const int used = lstrlenW(prefix);
		lstrcpyW(name, prefix);
		const int made = count ? MultiByteToWideChar(CP_UTF8, 0, bytes, (int)count, name + used, NAME_CAPACITY - used - 1) : 0;
		if (SUCCEEDED(result) && (!count || !made))
			result = E_INVALIDARG;
		if (SUCCEEDED(result)) {
			name[used + made] = 0;
			result = index_string(index, WindowsGetStringRawBuffer(host, NULL), name, out);
		}
	}
	WindowsDeleteString(scheme);
	WindowsDeleteString(host);
	WindowsDeleteString(path);
	return result;
}

static HRESULT WINAPI loader_uri_string(void *iface, uri_type *uri, HSTRING *out) { return uri_string(loader_of(iface)->index, uri, out); }

TABLE(loader_table, 0, INSPECTABLE, (const void *)loader_string);
TABLE(loader2_table, 1, INSPECTABLE, (const void *)loader_uri_string);
static const struct face_iid loader_iids[] = {{&iid_loader, 0}, {&iid_loader2, 1}, {NULL, 0}};
static void destroy_loader(struct object *base) { resource_index_release(((struct loader *)base)->index); }
static const struct kind loader_kind = {"ResourceLoader", L"Windows.ApplicationModel.Resources.ResourceLoader", loader_iids, destroy_loader};

/* A loader of a kind for a subtree of the primary map of an index, Resources for none. It takes over the caller's reference to the index
 * given, and uses the app's index, kept for the process, for none. */
static HRESULT make_loader_of(struct resource_index *index, HSTRING name, const struct kind *kind, const void *const *const *tables,
	size_t count, void **out)
{
	*out = NULL;
	UINT32 length = 0;
	const WCHAR *text = name ? WindowsGetStringRawBuffer(name, &length) : NULL;
	if (!text) {
		text = L"Resources";
		length = (UINT32)lstrlenW(text);
	}
	while (length && *text == L'/')
		++text, --length;
	while (length && text[length - 1] == L'/')
		--length;
	HRESULT result = !length || length >= NAME_CAPACITY ? E_INVALIDARG : S_OK;
	if (SUCCEEDED(result) && !index && SUCCEEDED(result = app_resource_index(&index)))
		resource_index_reference(index);
	struct loader *self = SUCCEEDED(result) ? make(sizeof *self, kind, tables, count) : NULL;
	if (!self) {
		if (index)
			resource_index_release(index);
		return FAILED(result) ? result : E_OUTOFMEMORY;
	}
	self->index = index;
	memcpy(self->scope, text, length * sizeof(WCHAR));
	self->scope[length] = 0;
	*out = face_of(&self->base, 0);
	return S_OK;
}

static HRESULT make_loader(HSTRING name, void **out)
{
	static const void *const *const tables[] = {loader_table.slots, loader2_table.slots};
	if (!out)
		return E_POINTER;
	if (name && !WindowsGetStringLen(name)) {
		*out = NULL;
		return E_INVALIDARG;
	}
	return make_loader_of(NULL, name, &loader_kind, tables, ARRAYSIZE(tables), out);
}

static HRESULT WINAPI loader_activate(void *iface, IInspectable **out) { return make_loader(NULL, (void **)out); }
static HRESULT WINAPI loader_by_name(void *iface, HSTRING name, void **out) { return name ? make_loader(name, out) : E_INVALIDARG; }
static HRESULT WINAPI loader_reference(void *iface, uri_type *uri, HSTRING *out) { return uri_string(NULL, uri, out); }
static HRESULT WINAPI loader_for_view(void *iface, void **out) { return make_loader(NULL, out); }
static HRESULT WINAPI loader_for_view_named(void *iface, HSTRING name, void **out) { return name ? make_loader(name, out) : E_INVALIDARG; }
static HRESULT WINAPI loader_for_context(void *iface, IInspectable *context, void **out) { return make_loader(NULL, out); }

static HRESULT WINAPI loader_default_path(void *iface, HSTRING package, HSTRING *out)
{
	WCHAR path[MAX_PATH], current[PACKAGE_FULL_NAME_MAX_LENGTH + 1];
	UINT32 size = ARRAYSIZE(current), length = 0;
	if (!out)
		return E_POINTER;
	*out = NULL;
	const WCHAR *name = WindowsGetStringRawBuffer(package, &length);
	const LONG error = GetCurrentPackageFullName(&size, current);
	if (error)
		return HRESULT_FROM_WIN32(error);
	if (length && CompareStringOrdinal(name, (int)length, current, -1, TRUE) != CSTR_EQUAL)
		return HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
	const HRESULT result = index_path(path);
	return FAILED(result) ? result : WindowsCreateString(path, (UINT32)lstrlenW(path), out);
}

TABLE(loader_class_table, 0, INSPECTABLE, (const void *)loader_activate);
TABLE(loader_factory_table, 1, INSPECTABLE, (const void *)loader_by_name);
TABLE(loader_statics_table, 2, INSPECTABLE, (const void *)loader_reference);
TABLE(loader_statics2_table, 3, INSPECTABLE, (const void *)loader_for_view, (const void *)loader_for_view_named, (const void *)loader_for_view,
	(const void *)loader_for_view_named);
TABLE(loader_statics3_table, 4, INSPECTABLE, (const void *)loader_for_context);
TABLE(loader_statics4_table, 5, INSPECTABLE, (const void *)loader_default_path);
static const struct face_iid loader_class_iids[] = {{&iid_factory, 0}, {&iid_loader_factory, 1}, {&iid_loader_statics, 2},
	{&iid_loader_statics2, 3}, {&iid_loader_statics3, 4}, {&iid_loader_statics4, 5}, {NULL, 0}};
static const struct kind loader_class_kind = {"ResourceLoader", L"Windows.ApplicationModel.Resources.ResourceLoader", loader_class_iids, NULL};
struct object resource_loader_class = {{loader_class_table.slots, loader_factory_table.slots, loader_statics_table.slots,
	loader_statics2_table.slots, loader_statics3_table.slots, loader_statics4_table.slots}, &loader_class_kind, 1};

/* ---- Microsoft.Windows.ApplicationModel.Resources.ResourceLoader, the Windows App SDK's: the same loader, of an index the app may name ---- */

static const IID iid_mrt_loader = {0xbc3f76bf, 0xda46, 0x54cd, {0x87, 0x15, 0x8b, 0x8a, 0xaf, 0x16, 0xea, 0xac}};
static const IID iid_mrt_loader_factory = {0x871f83aa, 0xfb34, 0x50d6, {0xb9, 0xb9, 0x2c, 0x35, 0xf3, 0xff, 0xc0, 0x04}};
static const IID iid_mrt_loader_statics = {0xec9c894a, 0x1466, 0x5f2f, {0x8e, 0xee, 0xa7, 0x0c, 0xbb, 0x2b, 0x51, 0xbb}};

TABLE(mrt_loader_table, 0, INSPECTABLE, (const void *)loader_string, (const void *)loader_uri_string);
static const struct face_iid mrt_loader_iids[] = {{&iid_mrt_loader, 0}, {NULL, 0}};
static const struct kind mrt_loader_kind = {"ResourceLoader", L"Microsoft.Windows.ApplicationModel.Resources.ResourceLoader", mrt_loader_iids,
	destroy_loader};
static const void *const *const mrt_loader_tables[] = {mrt_loader_table.slots};

static HRESULT WINAPI mrt_loader_activate(void *iface, IInspectable **out)
{
	return out ? make_loader_of(NULL, NULL, &mrt_loader_kind, mrt_loader_tables, 1, (void **)out) : E_POINTER;
}

/* A loader of the index in a file, for a subtree of its primary map: Resources for none. */
static HRESULT mrt_loader_of_file(HSTRING file, HSTRING subtree, void **out)
{
	struct resource_index *index;
	if (!out)
		return E_POINTER;
	*out = NULL;
	const HRESULT result = resource_index_open_named(file, &index);
	return SUCCEEDED(result) ? make_loader_of(index, subtree, &mrt_loader_kind, mrt_loader_tables, 1, out) : result;
}

static HRESULT WINAPI mrt_loader_of_file_default(void *iface, HSTRING file, void **out) { return mrt_loader_of_file(file, NULL, out); }

static HRESULT WINAPI mrt_loader_of_file_map(void *iface, HSTRING file, HSTRING subtree, void **out)
{
	return WindowsGetStringLen(subtree) ? mrt_loader_of_file(file, subtree, out) : E_INVALIDARG;
}

static HRESULT WINAPI mrt_loader_default_path(void *iface, HSTRING *out)
{
	WCHAR path[MAX_PATH];
	if (!out)
		return E_POINTER;
	*out = NULL;
	const HRESULT result = index_path(path);
	return FAILED(result) ? result : WindowsCreateString(path, (UINT32)lstrlenW(path), out);
}

TABLE(mrt_loader_class_table, 0, INSPECTABLE, (const void *)mrt_loader_activate);
TABLE(mrt_loader_factory_table, 1, INSPECTABLE, (const void *)mrt_loader_of_file_default, (const void *)mrt_loader_of_file_map);
TABLE(mrt_loader_statics_table, 2, INSPECTABLE, (const void *)mrt_loader_default_path);
static const struct face_iid mrt_loader_class_iids[] = {{&iid_factory, 0}, {&iid_mrt_loader_factory, 1}, {&iid_mrt_loader_statics, 2},
	{NULL, 0}};
static const struct kind mrt_loader_class_kind = {"ResourceLoader", L"Microsoft.Windows.ApplicationModel.Resources.ResourceLoader",
	mrt_loader_class_iids, NULL};
struct object mrt_loader_class = {{mrt_loader_class_table.slots, mrt_loader_factory_table.slots, mrt_loader_statics_table.slots},
	&mrt_loader_class_kind, 1};
