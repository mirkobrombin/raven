/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven shell component: the common file dialogs, shell items and the class registry behind CoCreateInstance.
 *
 * The dialogs are Raven code: one dialog template built in memory serves GetOpenFileName, GetSaveFileName and the
 * IFileOpenDialog / IFileSaveDialog objects, listing directories through the file system API of the guest. */
#define CINTERFACE
#define COBJMACROS
#define WIN32_LEAN_AND_MEAN
#define WINVER 0x0601
#define _WIN32_WINNT 0x0601
#include <windows.h>
#include <commdlg.h>
#include <shobjidl.h>
#include <shlobj.h>
#include <servprov.h>
#include <propsys.h>
#include "writable_choice.h"
#include <shellapi.h>
#include <limits.h>
#include <string.h>
#include <stddef.h>

#include "shell.h"

/* RAVEN_TRACE_SHELL names a file that receives one line per interface request and dialog call. */
static void trace(const char *text, const GUID *iid)
{
	WCHAR path[MAX_PATH];
	char line[160];
	DWORD written, count = 0;
	HANDLE file;
	if (!GetEnvironmentVariableW(L"RAVEN_TRACE_SHELL", path, MAX_PATH))
		return;
	while (text[count] && count < 100)
		line[count] = text[count], ++count;
	if (iid) {
		static const char digits[] = "0123456789abcdef";
		const unsigned char *bytes = (const unsigned char *)iid;
		unsigned index;
		line[count++] = ' ';
		for (index = 0; index < 16; ++index)
			line[count++] = digits[bytes[index] >> 4], line[count++] = digits[bytes[index] & 15];
	}
	line[count++] = '\n';
	file = CreateFileW(path, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
	if (file == INVALID_HANDLE_VALUE)
		return;
	WriteFile(file, line, count, &written, NULL);
	CloseHandle(file);
}

/* Shell items ----------------------------------------------------------------------------------------------- */

typedef struct {
	IShellItem2Vtbl *vtbl;
	LONG refs;
	WCHAR path[MAX_PATH];
} Item;

typedef struct {
	IShellItemArrayVtbl *vtbl;
	LONG refs;
	UINT count;
	IShellItem *items[MAX_RESULTS];
} ItemArray;

static BOOL same_iid(REFIID a, REFIID b)
{
	const DWORD *left = (const DWORD *)a, *right = (const DWORD *)b;
	return left[0] == right[0] && left[1] == right[1] && left[2] == right[2] && left[3] == right[3];
}

static HRESULT STDMETHODCALLTYPE item_query(IShellItem2 *self, REFIID iid, void **out)
{
	if (same_iid(iid, &IID_IUnknown) || same_iid(iid, &IID_IShellItem) || same_iid(iid, &IID_IShellItem2)) {
		*out = self;
		InterlockedIncrement(&((Item *)self)->refs);
		return S_OK;
	}
	*out = NULL;
	return E_NOINTERFACE;
}

static ULONG STDMETHODCALLTYPE item_add_ref(IShellItem2 *self) { return (ULONG)InterlockedIncrement(&((Item *)self)->refs); }

static ULONG STDMETHODCALLTYPE item_release(IShellItem2 *self)
{
	LONG left = InterlockedDecrement(&((Item *)self)->refs);
	if (!left)
		HeapFree(GetProcessHeap(), 0, self);
	return (ULONG)left;
}

static HRESULT STDMETHODCALLTYPE item_bind(IShellItem2 *self, IBindCtx *context, REFGUID handler, REFIID iid, void **out)
{
	*out = NULL;
	return E_NOTIMPL;
}

static HRESULT STDMETHODCALLTYPE item_parent(IShellItem2 *self, IShellItem **parent);

/* SIGDN_URL: a file URL, file:///C:/folder/name, with the characters a URL does not carry as they are escaped as UTF-8. */
static WCHAR *file_url(const WCHAR *path)
{
	static const char hex[] = "0123456789ABCDEF";
	const size_t length = lstrlenW(path);
	WCHAR *url = CoTaskMemAlloc((8 + length * 9 + 1) * sizeof(WCHAR));
	size_t at = 0, index;
	if (!url)
		return NULL;
	for (index = 0; index < 8; ++index)
		url[at++] = L"file:///"[index];
	for (index = 0; index < length; ++index) {
		const WCHAR c = path[index];
		unsigned char bytes[4];
		int count = 0, byte;
		if (c == L'\\') {
			url[at++] = L'/';
			continue;
		}
		if ((c >= L'a' && c <= L'z') || (c >= L'A' && c <= L'Z') || (c >= L'0' && c <= L'9') || c == L'-' || c == L'.' || c == L'_' ||
			c == L'~' || c == L':' || c == L'/') {
			url[at++] = c;
			continue;
		}
		count = WideCharToMultiByte(CP_UTF8, 0, path + index, IS_HIGH_SURROGATE(c) && index + 1 < length ? 2 : 1, (char *)bytes, 4, NULL, NULL);
		if (IS_HIGH_SURROGATE(c) && index + 1 < length)
			++index;
		for (byte = 0; byte < count; ++byte) {
			url[at++] = L'%';
			url[at++] = hex[bytes[byte] >> 4];
			url[at++] = hex[bytes[byte] & 15];
		}
	}
	url[at] = 0;
	return url;
}

static HRESULT STDMETHODCALLTYPE item_display_name(IShellItem2 *self, SIGDN kind, LPWSTR *name)
{
	const WCHAR *source = ((Item *)self)->path;
	size_t length;
	WCHAR *copy;
	if ((DWORD)kind == 0x80068000) {
		*name = file_url(source);
		return *name ? S_OK : E_OUTOFMEMORY;
	}
	if ((DWORD)kind != 0x80058000 && (DWORD)kind != 0x80028000 && (DWORD)kind != 0x8004c000)
		source = file_part(source);
	length = lstrlenW(source);
	copy = CoTaskMemAlloc((length + 1) * sizeof(WCHAR));
	if (!copy) {
		*name = NULL;
		return E_OUTOFMEMORY;
	}
	memcpy(copy, source, (length + 1) * sizeof(WCHAR));
	*name = copy;
	return S_OK;
}

static HRESULT STDMETHODCALLTYPE item_attributes(IShellItem2 *self, SFGAOF mask, SFGAOF *out)
{
	DWORD attributes = GetFileAttributesW(((Item *)self)->path);
	SFGAOF value = 0;
	if (attributes != INVALID_FILE_ATTRIBUTES) {
		value |= SFGAO_FILESYSTEM;
		if (attributes & FILE_ATTRIBUTE_DIRECTORY)
			value |= SFGAO_FOLDER;
	}
	*out = value & mask;
	return (value & mask) == mask ? S_OK : S_FALSE;
}

static HRESULT STDMETHODCALLTYPE item_compare(IShellItem2 *self, IShellItem *other, SICHINTF hint, int *order)
{
	LPWSTR text = NULL;
	HRESULT result = IShellItem_GetDisplayName(other, SIGDN_FILESYSPATH, &text);
	if (FAILED(result))
		return result;
	*order = lstrcmpiW(((Item *)self)->path, text);
	CoTaskMemFree(text);
	return *order ? S_FALSE : S_OK;
}

/* IShellItem2: the properties are those the file system keeps for the path, read through the same store
 * SHGetPropertyStoreFromParsingName gives, each time they are asked for. WPF's file dialogs ask for this interface for the
 * folder they start in and end the program on anything but success. */
HRESULT WINAPI SHGetPropertyStoreFromParsingName(PCWSTR path, IBindCtx *context, GETPROPERTYSTOREFLAGS flags, REFIID iid, void **out);

static HRESULT STDMETHODCALLTYPE item_store(IShellItem2 *self, GETPROPERTYSTOREFLAGS flags, REFIID iid, void **out)
{
	if (!out)
		return E_POINTER;
	return SHGetPropertyStoreFromParsingName(((Item *)self)->path, NULL, flags, iid, out);
}

static HRESULT STDMETHODCALLTYPE item_store_with(IShellItem2 *self, GETPROPERTYSTOREFLAGS flags, IUnknown *creator, REFIID iid, void **out)
{
	return item_store(self, flags, iid, out);
}

/* The store holds every property the item has, so it serves any set of keys. */
static HRESULT STDMETHODCALLTYPE item_store_keys(IShellItem2 *self, const PROPERTYKEY *keys, UINT count, GETPROPERTYSTOREFLAGS flags,
	REFIID iid, void **out)
{
	return item_store(self, flags, iid, out);
}

/* Descriptions belong to the property system, which the item does not reach. */
static HRESULT STDMETHODCALLTYPE item_descriptions(IShellItem2 *self, REFPROPERTYKEY key, REFIID iid, void **out)
{
	if (!out)
		return E_POINTER;
	*out = NULL;
	return E_NOTIMPL;
}

/* Nothing is cached: every property is read from the file system when it is asked for. */
static HRESULT STDMETHODCALLTYPE item_update(IShellItem2 *self, IBindCtx *context) { return S_OK; }

static HRESULT STDMETHODCALLTYPE item_property(IShellItem2 *self, REFPROPERTYKEY key, PROPVARIANT *value)
{
	IPropertyStore *store = NULL;
	HRESULT result;
	if (!value)
		return E_POINTER;
	PropVariantInit(value);
	result = item_store(self, GPS_DEFAULT, &IID_IPropertyStore, (void **)&store);
	if (FAILED(result))
		return result;
	result = IPropertyStore_GetValue(store, key, value);
	IPropertyStore_Release(store);
	return result;
}

/* A property the item does not have is an error for the typed getters, which have no value to give for it. */
static HRESULT item_typed(IShellItem2 *self, REFPROPERTYKEY key, PROPVARIANT *value)
{
	HRESULT result = item_property(self, key, value);
	if (SUCCEEDED(result) && value->vt == VT_EMPTY)
		return HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
	return result;
}

static HRESULT item_number(IShellItem2 *self, REFPROPERTYKEY key, BOOL is_signed, LONGLONG low, ULONGLONG high, ULONGLONG *number)
{
	PROPVARIANT value;
	HRESULT result = item_typed(self, key, &value);
	BOOL negative = FALSE;
	if (FAILED(result))
		return result;
	switch (value.vt) {
	case VT_UI1: *number = value.bVal; break;
	case VT_UI2: *number = value.uiVal; break;
	case VT_UI4: *number = value.ulVal; break;
	case VT_UI8: *number = value.uhVal.QuadPart; break;
	case VT_I1: *number = (ULONGLONG)(LONGLONG)value.cVal; negative = value.cVal < 0; break;
	case VT_I2: *number = (ULONGLONG)(LONGLONG)value.iVal; negative = value.iVal < 0; break;
	case VT_I4: *number = (ULONGLONG)(LONGLONG)value.lVal; negative = value.lVal < 0; break;
	case VT_I8: *number = (ULONGLONG)value.hVal.QuadPart; negative = value.hVal.QuadPart < 0; break;
	case VT_BOOL: *number = value.boolVal ? 1 : 0; break;
	default:
		PropVariantClear(&value);
		return TYPE_E_TYPEMISMATCH;
	}
	if (negative ? !is_signed || (LONGLONG)*number < low : *number > high)
		return HRESULT_FROM_WIN32(ERROR_ARITHMETIC_OVERFLOW);
	return S_OK;
}

static HRESULT STDMETHODCALLTYPE item_clsid(IShellItem2 *self, REFPROPERTYKEY key, CLSID *out)
{
	PROPVARIANT value;
	HRESULT result = item_typed(self, key, &value);
	ZeroMemory(out, sizeof(*out));
	if (FAILED(result))
		return result;
	if (value.vt != VT_CLSID) {
		PropVariantClear(&value);
		return TYPE_E_TYPEMISMATCH;
	}
	*out = *value.puuid;
	PropVariantClear(&value);
	return S_OK;
}

static HRESULT STDMETHODCALLTYPE item_file_time(IShellItem2 *self, REFPROPERTYKEY key, FILETIME *out)
{
	PROPVARIANT value;
	HRESULT result = item_typed(self, key, &value);
	ZeroMemory(out, sizeof(*out));
	if (FAILED(result))
		return result;
	if (value.vt != VT_FILETIME) {
		PropVariantClear(&value);
		return TYPE_E_TYPEMISMATCH;
	}
	*out = value.filetime;
	return S_OK;
}

static HRESULT STDMETHODCALLTYPE item_int32(IShellItem2 *self, REFPROPERTYKEY key, int *out)
{
	ULONGLONG number = 0;
	HRESULT result = item_number(self, key, TRUE, INT_MIN, INT_MAX, &number);
	*out = SUCCEEDED(result) ? (int)(LONGLONG)number : 0;
	return result;
}

/* The text is handed over as it came from the store, allocated with CoTaskMemAlloc for the caller to free. */
static HRESULT STDMETHODCALLTYPE item_string(IShellItem2 *self, REFPROPERTYKEY key, LPWSTR *out)
{
	PROPVARIANT value;
	HRESULT result = item_typed(self, key, &value);
	*out = NULL;
	if (FAILED(result))
		return result;
	if (value.vt != VT_LPWSTR) {
		PropVariantClear(&value);
		return TYPE_E_TYPEMISMATCH;
	}
	*out = value.pwszVal;
	return S_OK;
}

static HRESULT STDMETHODCALLTYPE item_uint32(IShellItem2 *self, REFPROPERTYKEY key, ULONG *out)
{
	ULONGLONG number = 0;
	HRESULT result = item_number(self, key, FALSE, 0, ULONG_MAX, &number);
	*out = SUCCEEDED(result) ? (ULONG)number : 0;
	return result;
}

static HRESULT STDMETHODCALLTYPE item_uint64(IShellItem2 *self, REFPROPERTYKEY key, ULONGLONG *out)
{
	ULONGLONG number = 0;
	HRESULT result = item_number(self, key, FALSE, 0, ~0ULL, &number);
	*out = SUCCEEDED(result) ? number : 0;
	return result;
}

static HRESULT STDMETHODCALLTYPE item_bool(IShellItem2 *self, REFPROPERTYKEY key, BOOL *out)
{
	ULONGLONG number = 0;
	HRESULT result = item_number(self, key, TRUE, LLONG_MIN, ~0ULL, &number);
	*out = SUCCEEDED(result) && number;
	return result;
}

static IShellItem2Vtbl item_vtbl = {
	item_query, item_add_ref, item_release, item_bind, item_parent, item_display_name, item_attributes, item_compare,
	item_store, item_store_with, item_store_keys, item_descriptions, item_update, item_property, item_clsid, item_file_time,
	item_int32, item_string, item_uint32, item_uint64, item_bool
};

static HRESULT make_item(const WCHAR *path, IShellItem **out)
{
	Item *item = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(Item));
	if (!item)
		return E_OUTOFMEMORY;
	item->vtbl = &item_vtbl;
	item->refs = 1;
	copy_text(item->path, MAX_PATH, path);
	*out = (IShellItem *)item;
	return S_OK;
}

static HRESULT STDMETHODCALLTYPE item_parent(IShellItem2 *self, IShellItem **parent)
{
	WCHAR dir[MAX_PATH];
	copy_text(dir, MAX_PATH, ((Item *)self)->path);
	parent_directory(dir);
	return make_item(dir, parent);
}

static HRESULT STDMETHODCALLTYPE array_query(IShellItemArray *self, REFIID iid, void **out)
{
	if (same_iid(iid, &IID_IUnknown) || same_iid(iid, &IID_IShellItemArray)) {
		*out = self;
		InterlockedIncrement(&((ItemArray *)self)->refs);
		return S_OK;
	}
	*out = NULL;
	return E_NOINTERFACE;
}

static ULONG STDMETHODCALLTYPE array_add_ref(IShellItemArray *self) { return (ULONG)InterlockedIncrement(&((ItemArray *)self)->refs); }

static ULONG STDMETHODCALLTYPE array_release(IShellItemArray *self)
{
	ItemArray *array = (ItemArray *)self;
	LONG left = InterlockedDecrement(&array->refs);
	if (!left) {
		UINT index;
		for (index = 0; index < array->count; ++index)
			IShellItem_Release(array->items[index]);
		HeapFree(GetProcessHeap(), 0, array);
	}
	return (ULONG)left;
}

static HRESULT STDMETHODCALLTYPE array_bind(IShellItemArray *s, IBindCtx *c, REFGUID h, REFIID i, void **o) { *o = NULL; return E_NOTIMPL; }
static HRESULT STDMETHODCALLTYPE array_store(IShellItemArray *s, GETPROPERTYSTOREFLAGS f, REFIID i, void **o) { *o = NULL; return E_NOTIMPL; }
static HRESULT STDMETHODCALLTYPE array_descriptions(IShellItemArray *s, REFPROPERTYKEY k, REFIID i, void **o) { *o = NULL; return E_NOTIMPL; }
static HRESULT STDMETHODCALLTYPE array_attributes(IShellItemArray *s, SIATTRIBFLAGS f, SFGAOF m, SFGAOF *o) { *o = 0; return E_NOTIMPL; }
static HRESULT STDMETHODCALLTYPE array_count(IShellItemArray *self, DWORD *count) { *count = ((ItemArray *)self)->count; return S_OK; }

static HRESULT STDMETHODCALLTYPE array_item(IShellItemArray *self, DWORD index, IShellItem **item)
{
	ItemArray *array = (ItemArray *)self;
	if (index >= array->count) {
		*item = NULL;
		return E_INVALIDARG;
	}
	*item = array->items[index];
	IShellItem_AddRef(*item);
	return S_OK;
}

static HRESULT STDMETHODCALLTYPE array_enum(IShellItemArray *s, IEnumShellItems **o) { *o = NULL; return E_NOTIMPL; }

static IShellItemArrayVtbl array_vtbl = {
	array_query, array_add_ref, array_release, array_bind, array_store, array_descriptions, array_attributes, array_count, array_item, array_enum
};

/* IFileDialog ----------------------------------------------------------------------------------------------- */

typedef struct {
	void *vtbl;
	void *custom_vtbl; /* IFileDialogCustomize shares the object */
	void *window_vtbl; /* IOleWindow shares the object too */
	void *writable_vtbl; /* and the private interface of writable_choice.h */
	LONG refs;
	BOOL save;
	DialogState state;
	IFileDialogEvents *events; /* the program's handler, told what the person did before Show returns */
	BOOL showing;
	HWND owner;
} FileDialog;

static FileDialog *dialog_of(void *self) { return (FileDialog *)self; }
static FileDialog *dialog_of_custom(void *self) { return (FileDialog *)((char *)self - offsetof(FileDialog, custom_vtbl)); }
static FileDialog *dialog_of_window(void *self) { return (FileDialog *)((char *)self - offsetof(FileDialog, window_vtbl)); }
static FileDialog *dialog_of_writable(void *self) { return (FileDialog *)((char *)self - offsetof(FileDialog, writable_vtbl)); }

static HRESULT STDMETHODCALLTYPE fd_query(void *self, REFIID iid, void **out)
{
	FileDialog *dialog = dialog_of(self);
	trace("dialog QueryInterface", iid);
	if (same_iid(iid, &IID_IUnknown) || same_iid(iid, &IID_IModalWindow) || same_iid(iid, &IID_IFileDialog) ||
		same_iid(iid, dialog->save ? &IID_IFileSaveDialog : &IID_IFileOpenDialog)) {
		*out = self;
		InterlockedIncrement(&dialog->refs);
		return S_OK;
	}
	if (same_iid(iid, &IID_IFileDialogCustomize)) {
		*out = &dialog->custom_vtbl;
		InterlockedIncrement(&dialog->refs);
		return S_OK;
	}
	if (same_iid(iid, &IID_IOleWindow)) {
		*out = &dialog->window_vtbl;
		InterlockedIncrement(&dialog->refs);
		return S_OK;
	}
	if (!dialog->save && same_iid(iid, &iid_raven_writable_choice)) {
		*out = &dialog->writable_vtbl;
		InterlockedIncrement(&dialog->refs);
		return S_OK;
	}
	*out = NULL;
	return E_NOINTERFACE;
}

static ULONG STDMETHODCALLTYPE fd_add_ref(void *self) { return (ULONG)InterlockedIncrement(&dialog_of(self)->refs); }

static ULONG STDMETHODCALLTYPE fd_release(void *self)
{
	LONG left = InterlockedDecrement(&dialog_of(self)->refs);
	if (!left) {
		if (dialog_of(self)->events)
			IFileDialogEvents_Release(dialog_of(self)->events);
		HeapFree(GetProcessHeap(), 0, self);
	}
	return (ULONG)left;
}

static HRESULT STDMETHODCALLTYPE fd_show(void *self, HWND owner)
{
	FileDialog *dialog = dialog_of(self);
	HRESULT result = S_OK;
	trace("dialog Show", NULL);
	dialog->showing = TRUE;
	dialog->owner = owner;
	for (;;) {
		dialog->state.has_result = FALSE;
		if (!run_dialog(owner, &dialog->state)) {
			result = HRESULT_FROM_WIN32(ERROR_CANCELLED);
			break;
		}
		/* The handler hears of the folder and the selection the person ended in, then of the choice itself: many programs read the
		 * results there and only there. A handler that refuses the choice keeps the dialog open, so it is shown again. */
		if (!dialog->events)
			break;
		IFileDialogEvents_OnFolderChange(dialog->events, (IFileDialog *)self);
		IFileDialogEvents_OnSelectionChange(dialog->events, (IFileDialog *)self);
		if (IFileDialogEvents_OnFileOk(dialog->events, (IFileDialog *)self) != S_FALSE)
			break;
	}
	dialog->showing = FALSE;
	dialog->owner = NULL;
	return result;
}

static HRESULT STDMETHODCALLTYPE fd_set_types(void *self, UINT count, const COMDLG_FILTERSPEC *specs)
{
	DialogState *state = &dialog_of(self)->state;
	UINT index;
	if (count > MAX_FILTERS)
		count = MAX_FILTERS;
	for (index = 0; index < count; ++index) {
		copy_text(state->filters[index].name, 64, specs[index].pszName);
		copy_text(state->filters[index].spec, 256, specs[index].pszSpec);
	}
	state->filter_count = count;
	if (state->filter_index < 1 || state->filter_index > count)
		state->filter_index = count ? 1 : 0;
	return S_OK;
}

static HRESULT STDMETHODCALLTYPE fd_set_index(void *self, UINT index) { dialog_of(self)->state.filter_index = index; return S_OK; }
static HRESULT STDMETHODCALLTYPE fd_get_index(void *self, UINT *index) { *index = dialog_of(self)->state.filter_index; return S_OK; }
/* One handler at a time, which is all a dialog shown by one program needs; the cookie names it. */
static HRESULT STDMETHODCALLTYPE fd_advise(void *self, IFileDialogEvents *events, DWORD *cookie)
{
	FileDialog *dialog = dialog_of(self);
	if (!events || !cookie)
		return E_INVALIDARG;
	IFileDialogEvents_AddRef(events);
	if (dialog->events)
		IFileDialogEvents_Release(dialog->events);
	dialog->events = events;
	*cookie = 1;
	return S_OK;
}

static HRESULT STDMETHODCALLTYPE fd_unadvise(void *self, DWORD cookie)
{
	FileDialog *dialog = dialog_of(self);
	if (cookie != 1 || !dialog->events)
		return E_INVALIDARG;
	IFileDialogEvents_Release(dialog->events);
	dialog->events = NULL;
	return S_OK;
}
static HRESULT STDMETHODCALLTYPE fd_set_options(void *self, FILEOPENDIALOGOPTIONS options) { dialog_of(self)->state.options = options; return S_OK; }
static HRESULT STDMETHODCALLTYPE fd_get_options(void *self, FILEOPENDIALOGOPTIONS *options) { *options = dialog_of(self)->state.options; return S_OK; }

static HRESULT item_path(IShellItem *item, WCHAR *out)
{
	LPWSTR text = NULL;
	HRESULT result = IShellItem_GetDisplayName(item, SIGDN_FILESYSPATH, &text);
	if (FAILED(result))
		return result;
	copy_text(out, MAX_PATH, text);
	CoTaskMemFree(text);
	return S_OK;
}

static HRESULT STDMETHODCALLTYPE fd_set_folder(void *self, IShellItem *item)
{
	WCHAR path[MAX_PATH];
	HRESULT result = item ? item_path(item, path) : E_INVALIDARG;
	if (SUCCEEDED(result))
		copy_text(dialog_of(self)->state.dir, MAX_PATH, path);
	return result;
}

static HRESULT STDMETHODCALLTYPE fd_get_folder(void *self, IShellItem **item)
{
	return make_item(dialog_of(self)->state.dir, item);
}

static HRESULT STDMETHODCALLTYPE fd_get_selection(void *self, IShellItem **item)
{
	DialogState *state = &dialog_of(self)->state;
	if (!state->has_result) {
		*item = NULL;
		return HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
	}
	return make_item(state->result, item);
}

static HRESULT STDMETHODCALLTYPE fd_set_name(void *self, LPCWSTR name) { copy_text(dialog_of(self)->state.name, MAX_PATH, name); return S_OK; }

static HRESULT STDMETHODCALLTYPE fd_get_name(void *self, LPWSTR *name)
{
	DialogState *state = &dialog_of(self)->state;
	const WCHAR *source = state->has_result ? file_part(state->result) : state->name;
	WCHAR *copy = CoTaskMemAlloc((lstrlenW(source) + 1) * sizeof(WCHAR));
	if (!copy)
		return E_OUTOFMEMORY;
	lstrcpyW(copy, source);
	*name = copy;
	return S_OK;
}

static HRESULT STDMETHODCALLTYPE fd_set_title(void *self, LPCWSTR text) { copy_text(dialog_of(self)->state.title, 128, text); return S_OK; }
static HRESULT STDMETHODCALLTYPE fd_set_ok(void *self, LPCWSTR text) { copy_text(dialog_of(self)->state.ok_label, 32, text); return S_OK; }
static HRESULT STDMETHODCALLTYPE fd_set_name_label(void *self, LPCWSTR text) { copy_text(dialog_of(self)->state.name_label, 32, text); return S_OK; }

static HRESULT STDMETHODCALLTYPE fd_get_result(void *self, IShellItem **item)
{
	return fd_get_selection(self, item);
}

static HRESULT STDMETHODCALLTYPE fd_add_place(void *self, IShellItem *item, FDAP placement) { return S_OK; }

static HRESULT STDMETHODCALLTYPE fd_set_extension(void *self, LPCWSTR text)
{
	if (text && text[0] == L'.')
		++text;
	copy_text(dialog_of(self)->state.defext, 16, text);
	return S_OK;
}

static HRESULT STDMETHODCALLTYPE fd_close(void *self, HRESULT result) { return S_OK; }
static HRESULT STDMETHODCALLTYPE fd_set_guid(void *self, REFGUID guid) { return S_OK; }
static HRESULT STDMETHODCALLTYPE fd_clear_client(void *self) { return S_OK; }
static HRESULT STDMETHODCALLTYPE fd_set_filter(void *self, IShellItemFilter *filter) { return S_OK; }

static HRESULT STDMETHODCALLTYPE fd_get_results(void *self, IShellItemArray **array)
{
	DialogState *state = &dialog_of(self)->state;
	ItemArray *created;
	if (!state->has_result) {
		*array = NULL;
		return HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
	}
	created = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(ItemArray));
	if (!created)
		return E_OUTOFMEMORY;
	created->vtbl = &array_vtbl;
	created->refs = 1;
	/* Every chosen file, or the one result of a dialog that chose a single path. */
	for (created->count = 0; created->count < (state->result_count ? state->result_count : 1); ++created->count)
		if (FAILED(make_item(state->result_count ? state->results[created->count] : state->result, &created->items[created->count]))) {
			IShellItemArray_Release((IShellItemArray *)created);
			return E_OUTOFMEMORY;
		}
	*array = (IShellItemArray *)created;
	return S_OK;
}

static HRESULT STDMETHODCALLTYPE fd_not_implemented() { return E_NOTIMPL; }

#define COMMON_ENTRIES \
	(void *)fd_query, (void *)fd_add_ref, (void *)fd_release, (void *)fd_show, (void *)fd_set_types, (void *)fd_set_index, \
	(void *)fd_get_index, (void *)fd_advise, (void *)fd_unadvise, (void *)fd_set_options, (void *)fd_get_options, \
	(void *)fd_set_folder /* default folder */, (void *)fd_set_folder, (void *)fd_get_folder, (void *)fd_get_selection, \
	(void *)fd_set_name, (void *)fd_get_name, (void *)fd_set_title, (void *)fd_set_ok, (void *)fd_set_name_label, \
	(void *)fd_get_result, (void *)fd_add_place, (void *)fd_set_extension, (void *)fd_close, (void *)fd_set_guid, \
	(void *)fd_clear_client, (void *)fd_set_filter

static void *open_vtbl[] = { COMMON_ENTRIES, (void *)fd_get_results, (void *)fd_get_results };
static void *save_vtbl[] = { COMMON_ENTRIES, (void *)fd_not_implemented, (void *)fd_not_implemented, (void *)fd_not_implemented,
	(void *)fd_not_implemented, (void *)fd_not_implemented };

/* IFileDialogCustomize: the controls are recorded and answer their state queries; check boxes are shown. */
static HRESULT STDMETHODCALLTYPE cu_query(void *self, REFIID iid, void **out) { return fd_query(dialog_of_custom(self), iid, out); }
static ULONG STDMETHODCALLTYPE cu_add_ref(void *self) { return fd_add_ref(dialog_of_custom(self)); }
static ULONG STDMETHODCALLTYPE cu_release(void *self) { return fd_release(dialog_of_custom(self)); }
static HRESULT STDMETHODCALLTYPE cu_ok() { trace("customize call", NULL); return S_OK; }
static HRESULT STDMETHODCALLTYPE cu_add_check(void *self, DWORD id, LPCWSTR label, BOOL checked)
{
	DialogState *state = &dialog_of_custom(self)->state;
	trace("customize AddCheckButton", NULL);
	if (state->check_count < MAX_CHECKS) {
		state->checks[state->check_count].id = id;
		state->checks[state->check_count].checked = checked;
		copy_text(state->checks[state->check_count].label, 64, label);
		++state->check_count;
	}
	return S_OK;
}
static HRESULT STDMETHODCALLTYPE cu_get_check(void *self, DWORD id, BOOL *checked)
{
	DialogState *state = &dialog_of_custom(self)->state;
	UINT index;
	for (index = 0; index < state->check_count; ++index)
		if (state->checks[index].id == id) {
			*checked = state->checks[index].checked;
			return S_OK;
		}
	return E_INVALIDARG;
}
static HRESULT STDMETHODCALLTYPE cu_set_check(void *self, DWORD id, BOOL checked)
{
	DialogState *state = &dialog_of_custom(self)->state;
	UINT index;
	for (index = 0; index < state->check_count; ++index)
		if (state->checks[index].id == id) {
			state->checks[index].checked = checked;
			return S_OK;
		}
	return E_INVALIDARG;
}

static void *custom_vtbl[] = {
	(void *)cu_query, (void *)cu_add_ref, (void *)cu_release, (void *)cu_ok /*EnableOpenDropDown*/, (void *)cu_ok /*AddMenu*/,
	(void *)cu_ok /*AddPushButton*/, (void *)cu_ok /*AddComboBox*/, (void *)cu_ok /*AddRadioButtonList*/, (void *)cu_add_check,
	(void *)cu_ok /*AddEditBox*/, (void *)cu_ok /*AddSeparator*/, (void *)cu_ok /*AddText*/, (void *)cu_ok /*SetControlLabel*/,
	(void *)cu_ok /*GetControlState*/, (void *)cu_ok /*SetControlState*/, (void *)cu_ok /*GetEditBoxText*/, (void *)cu_ok /*SetEditBoxText*/,
	(void *)cu_get_check, (void *)cu_set_check, (void *)cu_ok /*AddControlItem*/, (void *)cu_ok /*RemoveControlItem*/,
	(void *)cu_ok /*RemoveAllControlItems*/, (void *)cu_ok /*GetControlItemState*/, (void *)cu_ok /*SetControlItemState*/,
	(void *)cu_ok /*GetSelectedControlItem*/, (void *)cu_ok /*SetSelectedControlItem*/, (void *)cu_ok /*StartVisualGroup*/,
	(void *)cu_ok /*EndVisualGroup*/, (void *)cu_ok /*MakeProminent*/, (void *)cu_ok /*SetControlItemText*/
};

/* IOleWindow: the window the program's own prompts belong to while the dialog is shown, such as WPF's question whether to replace a
 * file. The dialog's window is closed by the time the handler hears of the choice, so that is the window the dialog was shown for. */
static HRESULT STDMETHODCALLTYPE ow_query(void *self, REFIID iid, void **out) { return fd_query(dialog_of_window(self), iid, out); }
static ULONG STDMETHODCALLTYPE ow_add_ref(void *self) { return fd_add_ref(dialog_of_window(self)); }
static ULONG STDMETHODCALLTYPE ow_release(void *self) { return fd_release(dialog_of_window(self)); }

static HRESULT STDMETHODCALLTYPE ow_window(void *self, HWND *window)
{
	FileDialog *dialog = dialog_of_window(self);
	if (!window)
		return E_POINTER;
	*window = dialog->owner;
	return dialog->showing ? S_OK : E_FAIL;
}

static HRESULT STDMETHODCALLTYPE ow_help(void *self, BOOL enter) { return E_NOTIMPL; }

static void *window_vtbl[] = { (void *)ow_query, (void *)ow_add_ref, (void *)ow_release, (void *)ow_window, (void *)ow_help };

static HRESULT STDMETHODCALLTYPE wc_query(void *self, REFIID iid, void **out) { return fd_query(dialog_of_writable(self), iid, out); }
static ULONG STDMETHODCALLTYPE wc_add_ref(void *self) { return fd_add_ref(dialog_of_writable(self)); }
static ULONG STDMETHODCALLTYPE wc_release(void *self) { return fd_release(dialog_of_writable(self)); }
static HRESULT STDMETHODCALLTYPE wc_allow(void *self) { dialog_of_writable(self)->state.writable = TRUE; return S_OK; }

static void *writable_vtbl[] = { (void *)wc_query, (void *)wc_add_ref, (void *)wc_release, (void *)wc_allow };

static HRESULT make_dialog(BOOL save, REFIID iid, void **out)
{
	FileDialog *dialog = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(FileDialog));
	HRESULT result;
	if (!dialog)
		return E_OUTOFMEMORY;
	dialog->vtbl = save ? save_vtbl : open_vtbl;
	dialog->custom_vtbl = custom_vtbl;
	dialog->window_vtbl = window_vtbl;
	dialog->writable_vtbl = writable_vtbl;
	dialog->refs = 1;
	dialog->save = save;
	dialog->state.save = save;
	dialog->state.options = FOS_PATHMUSTEXIST | (save ? FOS_OVERWRITEPROMPT : FOS_FILEMUSTEXIST);
	result = fd_query(dialog, iid, out);
	fd_release(dialog);
	return result;
}

HRESULT raven_make_shell_link(REFIID iid, void **out);
HRESULT raven_make_known_folder_manager(REFIID iid, void **out);
HRESULT raven_make_global_interface_table(REFIID iid, void **out);
HRESULT raven_create_registered(REFCLSID clsid, LPUNKNOWN outer, DWORD context, REFIID iid, void **out);
HRESULT raven_registered_class_object(REFCLSID clsid, DWORD context, REFIID iid, void **out);

/* Taskbar list ---------------------------------------------------------------------------------------------- */

/* The taskbar's buttons, progress, overlays and thumbnail toolbars belong to the desktop, which shows none of them for a guest: the
 * object takes every request and has nothing to change. */
typedef struct {
	ITaskbarList4 face;
	LONG refs;
} TaskbarObject;

static HRESULT STDMETHODCALLTYPE tl_query(ITaskbarList4 *self, REFIID iid, void **out)
{
	if (!out)
		return E_POINTER;
	if (same_iid(iid, &IID_IUnknown) || same_iid(iid, &IID_ITaskbarList) || same_iid(iid, &IID_ITaskbarList2) ||
		same_iid(iid, &IID_ITaskbarList3) || same_iid(iid, &IID_ITaskbarList4)) {
		*out = self;
		InterlockedIncrement(&((TaskbarObject *)self)->refs);
		return S_OK;
	}
	*out = NULL;
	return E_NOINTERFACE;
}
static ULONG STDMETHODCALLTYPE tl_add_ref(ITaskbarList4 *self) { return InterlockedIncrement(&((TaskbarObject *)self)->refs); }
static ULONG STDMETHODCALLTYPE tl_release(ITaskbarList4 *self)
{
	const LONG refs = InterlockedDecrement(&((TaskbarObject *)self)->refs);
	if (!refs)
		HeapFree(GetProcessHeap(), 0, self);
	return refs;
}
static HRESULT STDMETHODCALLTYPE tl_init(ITaskbarList4 *self) { return S_OK; }
static HRESULT STDMETHODCALLTYPE tl_window(ITaskbarList4 *self, HWND window) { return S_OK; }
static HRESULT STDMETHODCALLTYPE tl_fullscreen(ITaskbarList4 *self, HWND window, BOOL fullscreen) { return S_OK; }
static HRESULT STDMETHODCALLTYPE tl_progress(ITaskbarList4 *self, HWND window, ULONGLONG done, ULONGLONG total) { return S_OK; }
static HRESULT STDMETHODCALLTYPE tl_state(ITaskbarList4 *self, HWND window, TBPFLAG flags) { return S_OK; }
static HRESULT STDMETHODCALLTYPE tl_pair(ITaskbarList4 *self, HWND tab, HWND window) { return S_OK; }
static HRESULT STDMETHODCALLTYPE tl_active(ITaskbarList4 *self, HWND tab, HWND window, DWORD reserved) { return S_OK; }
static HRESULT STDMETHODCALLTYPE tl_buttons(ITaskbarList4 *self, HWND window, UINT count, LPTHUMBBUTTON buttons) { return S_OK; }
static HRESULT STDMETHODCALLTYPE tl_images(ITaskbarList4 *self, HWND window, HIMAGELIST images) { return S_OK; }
static HRESULT STDMETHODCALLTYPE tl_overlay(ITaskbarList4 *self, HWND window, HICON icon, LPCWSTR description) { return S_OK; }
static HRESULT STDMETHODCALLTYPE tl_tooltip(ITaskbarList4 *self, HWND window, LPCWSTR tip) { return S_OK; }
static HRESULT STDMETHODCALLTYPE tl_clip(ITaskbarList4 *self, HWND window, RECT *clip) { return S_OK; }
static HRESULT STDMETHODCALLTYPE tl_properties(ITaskbarList4 *self, HWND tab, STPFLAG flags) { return S_OK; }

static ITaskbarList4Vtbl taskbar_vtbl = {tl_query, tl_add_ref, tl_release, tl_init, tl_window, tl_window, tl_window, tl_window,
	tl_fullscreen, tl_progress, tl_state, tl_pair, tl_window, tl_pair, tl_active, tl_buttons, tl_buttons, tl_images, tl_overlay,
	tl_tooltip, tl_clip, tl_properties};

static HRESULT make_taskbar_list(REFIID iid, void **out)
{
	TaskbarObject *list = HeapAlloc(GetProcessHeap(), 0, sizeof *list);
	if (!list)
		return E_OUTOFMEMORY;
	list->face.lpVtbl = &taskbar_vtbl;
	list->refs = 1;
	const HRESULT result = tl_query(&list->face, iid, out);
	tl_release(&list->face);
	return result;
}

/* Global options ---------------------------------------------------------------------------------------------- */

static const CLSID global_options_class = {0x0000034b, 0x0000, 0x0000, {0xc0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x46}};
static const CLSID global_interface_table_class = {0x00000323, 0x0000, 0x0000, {0xc0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x46}};
static const IID global_options_iid = {0x0000015b, 0x0000, 0x0000, {0xc0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x46}};

/* The process-wide COM settings a program sets once while it starts, such as whether calls into its objects swallow exceptions. Every
 * object shares one table, as each one stands for the same process; nothing here acts on the values, which are only kept and read back. */
static ULONG_PTR global_options[COMGLB_UNMARSHALING_POLICY + 1];

typedef struct {
	IGlobalOptions face;
	LONG refs;
} OptionsObject;

static HRESULT STDMETHODCALLTYPE go_query(IGlobalOptions *self, REFIID iid, void **out)
{
	if (!out)
		return E_POINTER;
	if (same_iid(iid, &IID_IUnknown) || same_iid(iid, &global_options_iid)) {
		*out = self;
		InterlockedIncrement(&((OptionsObject *)self)->refs);
		return S_OK;
	}
	*out = NULL;
	return E_NOINTERFACE;
}
static ULONG STDMETHODCALLTYPE go_add_ref(IGlobalOptions *self) { return InterlockedIncrement(&((OptionsObject *)self)->refs); }
static ULONG STDMETHODCALLTYPE go_release(IGlobalOptions *self)
{
	const LONG refs = InterlockedDecrement(&((OptionsObject *)self)->refs);
	if (!refs)
		HeapFree(GetProcessHeap(), 0, self);
	return refs;
}
static HRESULT STDMETHODCALLTYPE go_set(IGlobalOptions *self, GLOBALOPT_PROPERTIES property, ULONG_PTR value)
{
	if (property < COMGLB_EXCEPTION_HANDLING || property > COMGLB_UNMARSHALING_POLICY)
		return E_INVALIDARG;
	global_options[property] = value;
	return S_OK;
}
static HRESULT STDMETHODCALLTYPE go_get(IGlobalOptions *self, GLOBALOPT_PROPERTIES property, ULONG_PTR *value)
{
	if (!value)
		return E_POINTER;
	if (property < COMGLB_EXCEPTION_HANDLING || property > COMGLB_UNMARSHALING_POLICY)
		return E_INVALIDARG;
	*value = global_options[property];
	return S_OK;
}

static IGlobalOptionsVtbl options_vtbl = {go_query, go_add_ref, go_release, go_set, go_get};

static HRESULT make_global_options(REFIID iid, void **out)
{
	OptionsObject *options = HeapAlloc(GetProcessHeap(), 0, sizeof *options);
	if (!options)
		return E_OUTOFMEMORY;
	options->face.lpVtbl = &options_vtbl;
	options->refs = 1;
	const HRESULT result = go_query(&options->face, iid, out);
	go_release(&options->face);
	return result;
}

/* The classes this component serves itself, which CoCreateInstance makes directly and CoGetClassObject through a class factory. */
static HRESULT make_builtin(REFCLSID clsid, REFIID iid, void **out, BOOL *served)
{
	*served = TRUE;
	if (same_iid(clsid, &global_options_class))
		return make_global_options(iid, out);
	if (same_iid(clsid, &CLSID_FileOpenDialog))
		return make_dialog(FALSE, iid, out);
	if (same_iid(clsid, &CLSID_FileSaveDialog))
		return make_dialog(TRUE, iid, out);
	if (same_iid(clsid, &CLSID_ShellLink))
		return raven_make_shell_link(iid, out);
	if (same_iid(clsid, &CLSID_TaskbarList))
		return make_taskbar_list(iid, out);
	if (same_iid(clsid, &CLSID_KnownFolderManager))
		return raven_make_known_folder_manager(iid, out);
	if (same_iid(clsid, &global_interface_table_class))
		return raven_make_global_interface_table(iid, out);
	*served = FALSE;
	return REGDB_E_CLASSNOTREG;
}

typedef struct {
	IClassFactory face;
	LONG refs;
	CLSID clsid;
} BuiltinFactory;

static HRESULT STDMETHODCALLTYPE bf_query(IClassFactory *self, REFIID iid, void **out)
{
	if (!out)
		return E_POINTER;
	if (same_iid(iid, &IID_IUnknown) || same_iid(iid, &IID_IClassFactory)) {
		*out = self;
		InterlockedIncrement(&((BuiltinFactory *)self)->refs);
		return S_OK;
	}
	*out = NULL;
	return E_NOINTERFACE;
}
static ULONG STDMETHODCALLTYPE bf_add_ref(IClassFactory *self) { return InterlockedIncrement(&((BuiltinFactory *)self)->refs); }
static ULONG STDMETHODCALLTYPE bf_release(IClassFactory *self)
{
	const LONG refs = InterlockedDecrement(&((BuiltinFactory *)self)->refs);
	if (!refs)
		HeapFree(GetProcessHeap(), 0, self);
	return refs;
}
static HRESULT STDMETHODCALLTYPE bf_create(IClassFactory *self, IUnknown *outer, REFIID iid, void **out)
{
	BOOL served;
	if (!out)
		return E_POINTER;
	*out = NULL;
	return outer ? CLASS_E_NOAGGREGATION : make_builtin(&((BuiltinFactory *)self)->clsid, iid, out, &served);
}
static HRESULT STDMETHODCALLTYPE bf_lock(IClassFactory *self, BOOL lock) { return S_OK; }
static IClassFactoryVtbl builtin_factory_vtbl = {bf_query, bf_add_ref, bf_release, bf_create, bf_lock};

static BOOL builtin_class(REFCLSID clsid)
{
	return same_iid(clsid, &CLSID_FileOpenDialog) || same_iid(clsid, &CLSID_FileSaveDialog) || same_iid(clsid, &CLSID_ShellLink) ||
		same_iid(clsid, &CLSID_TaskbarList) || same_iid(clsid, &CLSID_KnownFolderManager) || same_iid(clsid, &global_options_class) ||
		same_iid(clsid, &global_interface_table_class);
}


/* Class registry -------------------------------------------------------------------------------------------- */

/* Both creation entry points share this: programs that hook one of them call the other as the original, so neither may go through the
 * other's export. */
static HRESULT create_instance(REFCLSID clsid, LPUNKNOWN outer, DWORD context, REFIID iid, LPVOID *out)
{
	trace("CoCreateInstance", clsid);
	trace("  requested", iid);
	if (out)
		*out = NULL;
	if (!out)
		return E_POINTER;
	if (builtin_class(clsid)) {
		BOOL served;
		return outer ? CLASS_E_NOAGGREGATION : make_builtin(clsid, iid, out, &served);
	}
	/* Any other class is served by the library the registry names for it. */
	return raven_create_registered(clsid, outer, context, iid, out);
}

HRESULT WINAPI CoCreateInstance(REFCLSID clsid, LPUNKNOWN outer, DWORD context, REFIID iid, LPVOID *out)
{
	return create_instance(clsid, outer, context, iid, out);
}

HRESULT WINAPI CoGetClassObject(REFCLSID clsid, DWORD context, LPVOID server, REFIID iid, LPVOID *out)
{
	if (!out)
		return E_INVALIDARG;
	if (builtin_class(clsid)) {
		BuiltinFactory *factory = HeapAlloc(GetProcessHeap(), 0, sizeof *factory);
		if (!factory)
			return E_OUTOFMEMORY;
		factory->face.lpVtbl = &builtin_factory_vtbl;
		factory->refs = 1;
		factory->clsid = *clsid;
		const HRESULT result = bf_query(&factory->face, iid, out);
		bf_release(&factory->face);
		return result;
	}
	return raven_registered_class_object(clsid, context, iid, out);
}

/* One object asked for several interfaces at once. Every class here is served in the process, so a server name changes nothing. */
HRESULT WINAPI CoCreateInstanceEx(REFCLSID clsid, LPUNKNOWN outer, DWORD context, COSERVERINFO *server, DWORD count, MULTI_QI *results)
{
	IUnknown *object;
	DWORD found = 0;
	if (!count || !results)
		return E_INVALIDARG;
	for (DWORD index = 0; index < count; ++index) {
		results[index].pItf = NULL;
		results[index].hr = E_NOINTERFACE;
	}
	const HRESULT result = create_instance(clsid, outer, context, &IID_IUnknown, (void **)&object);
	if (FAILED(result)) {
		for (DWORD index = 0; index < count; ++index)
			results[index].hr = result;
		return result;
	}
	for (DWORD index = 0; index < count; ++index) {
		results[index].hr = IUnknown_QueryInterface(object, results[index].pIID, (void **)&results[index].pItf);
		if (SUCCEEDED(results[index].hr))
			++found;
	}
	IUnknown_Release(object);
	return found == count ? S_OK : found ? CO_S_NOTALLINTERFACES : E_NOINTERFACE;
}

/* shlwapi's table-driven QueryInterface: each entry gives an interface and the offset of its pointer from the object, a null identifier
 * ends the table, and IUnknown is the first entry's pointer. */
typedef struct {
	const IID *iid;
	DWORD offset;
} interface_entry;

HRESULT WINAPI QISearch(void *object, const interface_entry *table, REFIID iid, void **out)
{
	if (!out)
		return E_POINTER;
	*out = NULL;
	if (!object || !table || !iid)
		return E_POINTER;
	for (const interface_entry *entry = table; entry->iid; ++entry)
		if (same_iid(iid, entry->iid) || (entry == table && same_iid(iid, &IID_IUnknown))) {
			*out = (BYTE *)object + entry->offset;
			IUnknown_AddRef((IUnknown *)*out);
			return S_OK;
		}
	return E_NOINTERFACE;
}

/* shlwapi names this export by its ordinal (176): ask an object for a service through its service provider. */
HRESULT WINAPI IUnknown_QueryService(IUnknown *object, REFGUID service, REFIID iid, void **out)
{
	IServiceProvider *provider;
	HRESULT result;
	if (out)
		*out = NULL;
	if (!object || !out)
		return E_FAIL;
	result = IUnknown_QueryInterface(object, &IID_IServiceProvider, (void **)&provider);
	if (FAILED(result))
		return result;
	result = IServiceProvider_QueryService(provider, service, iid, out);
	IServiceProvider_Release(provider);
	return result;
}

HRESULT WINAPI SHCreateItemFromParsingName(PCWSTR path, IBindCtx *context, REFIID iid, void **out);

HRESULT WINAPI SHCreateItemFromIDList(PCIDLIST_ABSOLUTE list, REFIID iid, void **out)
{
	WCHAR path[MAX_PATH];
	if (!out)
		return E_POINTER;
	*out = NULL;
	/* The host answers this call, under the shell's name. */
	BOOL (WINAPI *path_of)(PCIDLIST_ABSOLUTE, LPWSTR) = (void *)GetProcAddress(LoadLibraryW(L"shell32.dll"), "SHGetPathFromIDListW");
	if (!list || !path_of || !path_of(list, path))
		return E_INVALIDARG;
	return SHCreateItemFromParsingName(path, NULL, iid, out);
}

PIDLIST_ABSOLUTE WINAPI ILCombine(PCIDLIST_ABSOLUTE first, PCUIDLIST_RELATIVE second);
void WINAPI ILFree(PIDLIST_RELATIVE list);

/* The item a list names, relative to a parent list or to a folder that knows its own, or absolute when neither is given. */
HRESULT WINAPI SHCreateShellItem(PCIDLIST_ABSOLUTE parent, IShellFolder *folder, PCUITEMID_CHILD child, IShellItem **out)
{
	if (!out)
		return E_POINTER;
	*out = NULL;
	if (!child)
		return E_INVALIDARG;
	PIDLIST_ABSOLUTE own = NULL;
	if (!parent && folder) {
		IPersistFolder2 *persist = NULL;
		if (FAILED(IShellFolder_QueryInterface(folder, &IID_IPersistFolder2, (void **)&persist)))
			return E_INVALIDARG;
		HRESULT result = IPersistFolder2_GetCurFolder(persist, &own);
		IPersistFolder2_Release(persist);
		if (FAILED(result))
			return result;
		parent = own;
	}
	PIDLIST_ABSOLUTE whole = parent ? ILCombine(parent, (PCUIDLIST_RELATIVE)child) : NULL;
	HRESULT result = SHCreateItemFromIDList(whole ? whole : (PCIDLIST_ABSOLUTE)child, &IID_IShellItem, (void **)out);
	if (whole)
		ILFree((PIDLIST_RELATIVE)whole);
	if (own)
		ILFree((PIDLIST_RELATIVE)own);
	return result;
}

HRESULT WINAPI SHCreateItemFromParsingName(PCWSTR path, IBindCtx *context, REFIID iid, void **out)
{
	IShellItem *item;
	HRESULT result;
	WCHAR full[MAX_PATH];
	if (out)
		*out = NULL;
	if (!path || !out)
		return E_INVALIDARG;
	if (is_absolute(path)) {
		copy_text(full, MAX_PATH, path);
	} else {
		GetCurrentDirectoryW(MAX_PATH, full);
		join_path(full, MAX_PATH, full, path);
	}
	if (GetFileAttributesW(full) == INVALID_FILE_ATTRIBUTES)
		return HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND);
	result = make_item(full, &item);
	if (SUCCEEDED(result)) {
		result = IShellItem_QueryInterface(item, iid, out);
		IShellItem_Release(item);
	}
	return result;
}

/* The same item for the other parts of this component, which reach it without the import the public header declares. */
HRESULT raven_item_from_path(const WCHAR *path, REFIID iid, void **out)
{
	return SHCreateItemFromParsingName(path, NULL, iid, out);
}

/* Classic dialogs ------------------------------------------------------------------------------------------- */

static void load_classic_filters(DialogState *state, const WCHAR *filter)
{
	state->filter_count = 0;
	while (filter && *filter && state->filter_count < MAX_FILTERS) {
		Filter *entry = &state->filters[state->filter_count];
		copy_text(entry->name, 64, filter);
		filter += lstrlenW(filter) + 1;
		if (!*filter)
			break;
		copy_text(entry->spec, 256, filter);
		filter += lstrlenW(filter) + 1;
		++state->filter_count;
	}
}

static BOOL classic_dialog(OPENFILENAMEW *request, BOOL save)
{
	DialogState *state = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(DialogState));
	BOOL accepted;
	if (!state)
		return FALSE;
	state->save = save;
	state->options = 0;
	if (request->Flags & OFN_FILEMUSTEXIST)
		state->options |= FOS_FILEMUSTEXIST;
	if (request->Flags & OFN_PATHMUSTEXIST)
		state->options |= FOS_PATHMUSTEXIST;
	if (request->Flags & OFN_OVERWRITEPROMPT)
		state->options |= FOS_OVERWRITEPROMPT;
	if (request->Flags & OFN_ALLOWMULTISELECT)
		state->options |= FOS_ALLOWMULTISELECT;
	load_classic_filters(state, request->lpstrFilter);
	state->filter_index = request->nFilterIndex ? request->nFilterIndex : 1;
	copy_text(state->title, 128, request->lpstrTitle);
	copy_text(state->dir, MAX_PATH, request->lpstrInitialDir);
	if (request->lpstrFile && request->lpstrFile[0]) {
		const WCHAR *initial = request->lpstrFile;
		if (is_absolute(initial)) {
			copy_text(state->name, MAX_PATH, file_part(initial));
			if (!state->dir[0]) {
				copy_text(state->dir, MAX_PATH, initial);
				parent_directory(state->dir);
			}
		} else {
			copy_text(state->name, MAX_PATH, initial);
		}
	}
	copy_text(state->defext, 16, request->lpstrDefExt);
	accepted = run_dialog(request->hwndOwner, state);
	if (accepted && state->result_count > 1) {
		/* Several files: the folder, then each name, each ended by a null and the list by another. */
		WCHAR *out = request->lpstrFile;
		size_t needed = lstrlenW(state->dir) + 2, at;
		UINT index;
		for (index = 0; index < state->result_count; ++index)
			needed += lstrlenW(file_part(state->results[index])) + 1;
		if (!out || needed > request->nMaxFile) {
			if (out && request->nMaxFile >= 2)
				*(WORD *)out = (WORD)needed;
			accepted = FALSE;
			SetLastError(ERROR_INSUFFICIENT_BUFFER);
		} else {
			lstrcpyW(out, state->dir);
			at = lstrlenW(out) + 1;
			request->nFileOffset = (WORD)at;
			request->nFileExtension = 0;
			for (index = 0; index < state->result_count; ++index) {
				lstrcpyW(out + at, file_part(state->results[index]));
				at += lstrlenW(out + at) + 1;
			}
			out[at] = 0;
			request->nFilterIndex = state->filter_index;
		}
	} else if (accepted) {
		/* A dialog that allows several files ends even one with a second null, which ends the list of names after the path. */
		const size_t length = lstrlenW(state->result), ends = (request->Flags & OFN_ALLOWMULTISELECT) ? 2 : 1;
		if (!request->lpstrFile || length + ends > request->nMaxFile) {
			request->nMaxFile = (DWORD)(length + ends);
			accepted = FALSE;
			SetLastError(ERROR_INSUFFICIENT_BUFFER);
		} else {
			const WCHAR *name = file_part(state->result);
			const WCHAR *dot = NULL;
			const WCHAR *scan;
			lstrcpyW(request->lpstrFile, state->result);
			request->lpstrFile[length + ends - 1] = 0;
			request->nFileOffset = (WORD)(name - state->result);
			for (scan = name; *scan; ++scan)
				if (*scan == L'.')
					dot = scan;
			request->nFileExtension = dot ? (WORD)(dot + 1 - state->result) : 0;
			request->nFilterIndex = state->filter_index;
			if (request->lpstrFileTitle && request->nMaxFileTitle)
				copy_text(request->lpstrFileTitle, request->nMaxFileTitle, name);
		}
	}
	HeapFree(GetProcessHeap(), 0, state);
	return accepted;
}

BOOL WINAPI GetOpenFileNameW(LPOPENFILENAMEW request) { return classic_dialog(request, FALSE); }
BOOL WINAPI GetSaveFileNameW(LPOPENFILENAMEW request) { return classic_dialog(request, TRUE); }
DWORD WINAPI CommDlgExtendedError(void) { return 0; }

short WINAPI GetFileTitleW(LPCWSTR file, LPWSTR title, WORD size)
{
	const WCHAR *name;
	size_t length;
	if (!file || !*file)
		return -1;
	name = file_part(file);
	length = lstrlenW(name);
	if (!title || length + 1 > size)
		return (short)(length + 1);
	lstrcpyW(title, name);
	return 0;
}

/* A property store in memory: a window's, which keeps the values a program sets on it (its application id, for one) for as long as
   the process runs, or a shell link's (see create_memory_store). Strings are copied; other values are kept as they are. */
typedef struct {
	PROPERTYKEY key;
	PROPVARIANT value;
} StoredProperty;

typedef struct {
	IPropertyStore store;
	LONG refs;
	HWND window;
	StoredProperty *items;
	DWORD count;
} WindowStore;

static WindowStore **window_stores;
static DWORD window_store_count;

static BOOL same_key(const PROPERTYKEY *a, const PROPERTYKEY *b)
{
	return InlineIsEqualGUID(&a->fmtid, &b->fmtid) && a->pid == b->pid;
}

static HRESULT copy_value(PROPVARIANT *to, const PROPVARIANT *from)
{
	*to = *from;
	if (from->vt == VT_LPWSTR && from->pwszVal) {
		size_t length = (size_t)lstrlenW(from->pwszVal) + 1;
		to->pwszVal = CoTaskMemAlloc(length * sizeof(WCHAR));
		if (!to->pwszVal)
			return E_OUTOFMEMORY;
		memcpy(to->pwszVal, from->pwszVal, length * sizeof(WCHAR));
	}
	return S_OK;
}

static HRESULT WINAPI store_query(IPropertyStore *self, REFIID iid, void **out)
{
	if (!out)
		return E_POINTER;
	if (InlineIsEqualGUID(iid, &IID_IUnknown) || InlineIsEqualGUID(iid, &IID_IPropertyStore)) {
		*out = self;
		InterlockedIncrement(&((WindowStore *)self)->refs);
		return S_OK;
	}
	*out = NULL;
	return E_NOINTERFACE;
}
static ULONG WINAPI store_reference(IPropertyStore *self) { return (ULONG)InterlockedIncrement(&((WindowStore *)self)->refs); }
static ULONG WINAPI store_release(IPropertyStore *self)
{
	WindowStore *store = (WindowStore *)self;
	const LONG left = InterlockedDecrement(&store->refs);
	if (!left) {
		for (DWORD index = 0; index < store->count; ++index)
			PropVariantClear(&store->items[index].value);
		HeapFree(GetProcessHeap(), 0, store->items);
		HeapFree(GetProcessHeap(), 0, store);
	}
	return (ULONG)left;
}
static HRESULT WINAPI store_count(IPropertyStore *self, DWORD *count)
{
	if (!count)
		return E_POINTER;
	*count = ((WindowStore *)self)->count;
	return S_OK;
}
static HRESULT WINAPI store_at(IPropertyStore *self, DWORD index, PROPERTYKEY *key)
{
	WindowStore *store = (WindowStore *)self;
	if (!key)
		return E_POINTER;
	if (index >= store->count)
		return E_INVALIDARG;
	*key = store->items[index].key;
	return S_OK;
}
static HRESULT WINAPI store_get(IPropertyStore *self, REFPROPERTYKEY key, PROPVARIANT *value)
{
	WindowStore *store = (WindowStore *)self;
	DWORD index;
	if (!key || !value)
		return E_POINTER;
	for (index = 0; index < store->count; ++index)
		if (same_key(&store->items[index].key, key))
			return copy_value(value, &store->items[index].value);
	memset(value, 0, sizeof(*value));
	return S_OK;
}
static HRESULT WINAPI store_set(IPropertyStore *self, REFPROPERTYKEY key, REFPROPVARIANT value)
{
	WindowStore *store = (WindowStore *)self;
	StoredProperty *grown;
	DWORD index;
	if (!key || !value)
		return E_POINTER;
	for (index = 0; index < store->count; ++index)
		if (same_key(&store->items[index].key, key)) {
			if (store->items[index].value.vt == VT_LPWSTR)
				CoTaskMemFree(store->items[index].value.pwszVal);
			return copy_value(&store->items[index].value, value);
		}
	grown = store->items ? HeapReAlloc(GetProcessHeap(), 0, store->items, (store->count + 1) * sizeof(StoredProperty))
		: HeapAlloc(GetProcessHeap(), 0, sizeof(StoredProperty));
	if (!grown)
		return E_OUTOFMEMORY;
	store->items = grown;
	store->items[store->count].key = *key;
	if (FAILED(copy_value(&store->items[store->count].value, value)))
		return E_OUTOFMEMORY;
	++store->count;
	return S_OK;
}
static HRESULT WINAPI store_commit(IPropertyStore *self) { return S_OK; }

static IPropertyStoreVtbl store_table = {store_query, store_reference, store_release, store_count, store_at, store_get, store_set, store_commit};

/* An empty store of the process's own, which goes when its last reference does. */
HRESULT create_memory_store(IPropertyStore **out)
{
	WindowStore *store = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(WindowStore));
	if (!store)
		return E_OUTOFMEMORY;
	store->store.lpVtbl = &store_table;
	store->refs = 1;
	*out = &store->store;
	return S_OK;
}

HRESULT WINAPI SHGetPropertyStoreForWindow(HWND window, REFIID iid, void **out)
{
	WindowStore *store = NULL, **grown;
	DWORD index;
	if (!out)
		return E_POINTER;
	*out = NULL;
	if (!IsWindow(window))
		return E_INVALIDARG;
	for (index = 0; index < window_store_count; ++index)
		if (window_stores[index]->window == window)
			store = window_stores[index];
	if (!store) {
		store = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(WindowStore));
		grown = window_stores ? HeapReAlloc(GetProcessHeap(), 0, window_stores, (window_store_count + 1) * sizeof(WindowStore *))
			: HeapAlloc(GetProcessHeap(), 0, sizeof(WindowStore *));
		if (!store || !grown)
			return E_OUTOFMEMORY;
		store->store.lpVtbl = &store_table;
		/* The list of windows holds one reference, so a window's store stays while the process runs. */
		store->refs = 1;
		store->window = window;
		window_stores = grown;
		window_stores[window_store_count++] = store;
	}
	return store_query(&store->store, iid, out);
}

/* Frees what a PROPVARIANT owns and empties it. */
HRESULT WINAPI PropVariantClear(PROPVARIANT *value)
{
	if (!value)
		return S_OK;
	switch (value->vt) {
	case VT_LPWSTR:
	case VT_LPSTR:
	case VT_CLSID:
		CoTaskMemFree(value->pwszVal);
		break;
	case VT_BSTR: {
		HMODULE automation = GetModuleHandleW(L"oleaut32.dll");
		void (WINAPI *free_string)(BSTR) = automation ? (void (WINAPI *)(BSTR))GetProcAddress(automation, "SysFreeString") : NULL;
		if (free_string)
			free_string(value->bstrVal);
		break;
	}
	case VT_UNKNOWN:
	case VT_DISPATCH:
		if (value->punkVal)
			IUnknown_Release(value->punkVal);
		break;
	case VT_BLOB:
		CoTaskMemFree(value->blob.pBlobData);
		break;
	default:
		break;
	}
	memset(value, 0, sizeof(*value));
	return S_OK;
}

/* The size of one element of a counted vector of fixed-size values; zero for element types that own memory or are not known. */
static SIZE_T vector_element(VARTYPE type)
{
	switch (type) {
	case VT_I1:
	case VT_UI1:
		return 1;
	case VT_I2:
	case VT_UI2:
	case VT_BOOL:
		return 2;
	case VT_I4:
	case VT_UI4:
	case VT_R4:
	case VT_ERROR:
		return 4;
	case VT_I8:
	case VT_UI8:
	case VT_R8:
	case VT_CY:
	case VT_DATE:
	case VT_FILETIME:
		return 8;
	case VT_CLSID:
		return sizeof(CLSID);
	default:
		return 0;
	}
}

/* A copy of memory from the task allocator; NULL stays NULL. */
static void *task_copy(const void *source, SIZE_T size)
{
	void *copy;
	if (!source)
		return NULL;
	if ((copy = CoTaskMemAlloc(size ? size : 1)))
		memcpy(copy, source, size);
	return copy;
}

/* Copies a PROPVARIANT with what it owns: strings, blobs, class identifiers and vectors are duplicated, interfaces referenced again. */
HRESULT WINAPI PropVariantCopy(PROPVARIANT *target, const PROPVARIANT *source)
{
	BOOL failed = FALSE;
	if (!target || !source)
		return E_INVALIDARG;
	*target = *source;
	switch (source->vt) {
	case VT_LPWSTR:
		target->pwszVal = task_copy(source->pwszVal, source->pwszVal ? (lstrlenW(source->pwszVal) + 1) * sizeof(WCHAR) : 0);
		failed = source->pwszVal && !target->pwszVal;
		break;
	case VT_LPSTR:
		target->pszVal = task_copy(source->pszVal, source->pszVal ? lstrlenA(source->pszVal) + 1 : 0);
		failed = source->pszVal && !target->pszVal;
		break;
	case VT_CLSID:
		target->puuid = task_copy(source->puuid, sizeof(CLSID));
		failed = source->puuid && !target->puuid;
		break;
	case VT_BLOB:
		target->blob.pBlobData = task_copy(source->blob.pBlobData, source->blob.cbSize);
		failed = source->blob.pBlobData && !target->blob.pBlobData;
		break;
	case VT_BSTR: {
		HMODULE automation = LoadLibraryW(L"oleaut32.dll");
		BSTR (WINAPI *copy_string)(LPCSTR, UINT) = automation ? (BSTR (WINAPI *)(LPCSTR, UINT))GetProcAddress(automation, "SysAllocStringByteLen") : NULL;
		if (source->bstrVal) {
			if (!copy_string)
				return E_OUTOFMEMORY;
			target->bstrVal = copy_string((LPCSTR)source->bstrVal, ((const UINT *)source->bstrVal)[-1]);
			failed = !target->bstrVal;
		}
		break;
	}
	case VT_UNKNOWN:
	case VT_DISPATCH:
		if (source->punkVal)
			IUnknown_AddRef(source->punkVal);
		break;
	default:
		if (source->vt & VT_VECTOR) {
			const VARTYPE element = source->vt & ~VT_VECTOR;
			const ULONG count = source->cac.cElems;
			if (element == VT_LPWSTR || element == VT_LPSTR) {
				target->calpwstr.pElems = CoTaskMemAlloc(count ? count * sizeof(LPWSTR) : 1);
				failed = !target->calpwstr.pElems;
				for (ULONG index = 0; !failed && index < count; ++index) {
					const void *text = source->calpwstr.pElems[index];
					const SIZE_T size = !text ? 0 : element == VT_LPWSTR ? (lstrlenW(text) + 1) * sizeof(WCHAR) : lstrlenA(text) + 1;
					target->calpwstr.pElems[index] = task_copy(text, size);
					failed = text && !target->calpwstr.pElems[index];
				}
				break;
			}
			const SIZE_T size = vector_element(element);
			if (!size)
				return DISP_E_BADVARTYPE;
			target->cac.pElems = task_copy(source->cac.pElems, count * size);
			failed = source->cac.pElems && !target->cac.pElems;
		} else if (source->vt & (VT_ARRAY | VT_BYREF)) {
			return DISP_E_BADVARTYPE;
		}
		break;
	}
	if (failed) {
		memset(target, 0, sizeof(*target));
		return E_OUTOFMEMORY;
	}
	return S_OK;
}

/* There is no taskbar here: it is not auto-hidden, has no position and holds no application bars. */
UINT_PTR WINAPI SHAppBarMessage(DWORD message, PAPPBARDATA data)
{
	switch (message) {
	case ABM_GETSTATE:
	case ABM_GETAUTOHIDEBAR:
	case 11: /* ABM_GETAUTOHIDEBAREX */
		return 0;
	default:
		return FALSE;
	}
}

/* The icons of a program or library are its RT_GROUP_ICON resources, counted in the order the resources list them; a negative index
 * names a resource identifier instead. An .ico file holds a single icon. */
struct icon_search {
	int wanted, seen;
	LPWSTR found;
	/* A group named by a string, as 7z.dll's first one is ("0"): the name lasts only while the resources are listed, so it is kept. */
	WCHAR name[64];
};

static BOOL CALLBACK icon_group(HMODULE module, LPCWSTR type, LPWSTR name, LONG_PTR context)
{
	struct icon_search *search = (struct icon_search *)context;
	if (search->wanted >= 0 && search->seen++ == search->wanted) {
		if (IS_INTRESOURCE(name)) {
			search->found = name;
		} else if (lstrlenW(name) < (int)(sizeof search->name / sizeof *search->name)) {
			lstrcpyW(search->name, name);
			search->found = search->name;
		}
		return FALSE;
	}
	if (search->wanted < 0)
		++search->seen;
	return TRUE;
}

static BOOL icon_file(LPCWSTR file)
{
	const size_t length = wcslen(file);
	return length > 4 && !lstrcmpiW(file + length - 4, L".ico");
}

/* Icons of the sizes asked for, zero for the system's large and small icon sizes. */
static UINT extract_sized(LPCWSTR file, int index, HICON *large, HICON *small, UINT count, int large_size, int small_size)
{
	HMODULE module;
	struct icon_search search = {-1, 0, NULL};
	UINT made = 0;
	if (!file)
		return 0;
	if (icon_file(file)) {
		if (index == -1 && !large && !small)
			return GetFileAttributesW(file) == INVALID_FILE_ATTRIBUTES ? 0 : 1;
		if (index != 0 || !count)
			return 0;
		if (large)
			*large = LoadImageW(NULL, file, IMAGE_ICON, large_size, large_size, LR_LOADFROMFILE);
		if (small)
			*small = LoadImageW(NULL, file, IMAGE_ICON, small_size, small_size, LR_LOADFROMFILE);
		return (large && *large) || (small && *small) ? 1 : 0;
	}
	if (!(module = LoadLibraryExW(file, NULL, LOAD_LIBRARY_AS_DATAFILE)))
		return 0;
	if (index == -1 && !large && !small) {
		EnumResourceNamesW(module, (LPCWSTR)RT_GROUP_ICON, icon_group, (LONG_PTR)&search);
		FreeLibrary(module);
		return (UINT)search.seen;
	}
	for (; made < count; ++made) {
		LPCWSTR name;
		HICON big = NULL, little = NULL;
		if (index < 0) {
			name = MAKEINTRESOURCEW(-index);
			if (made)
				break;
		} else {
			search.wanted = index + (int)made;
			search.seen = 0;
			search.found = NULL;
			EnumResourceNamesW(module, (LPCWSTR)RT_GROUP_ICON, icon_group, (LONG_PTR)&search);
			if (!search.found)
				break;
			name = search.found;
		}
		if (large)
			big = LoadImageW(module, name, IMAGE_ICON, large_size, large_size, 0);
		if (small)
			little = LoadImageW(module, name, IMAGE_ICON, small_size, small_size, 0);
		if ((large && !big) || (small && !little)) {
			if (big)
				DestroyIcon(big);
			if (little)
				DestroyIcon(little);
			break;
		}
		if (large)
			large[made] = big;
		if (small)
			small[made] = little;
	}
	FreeLibrary(module);
	return made;
}

UINT WINAPI ExtractIconExW(LPCWSTR file, int index, HICON *large, HICON *small, UINT count)
{
	return extract_sized(file, index, large, small, count, GetSystemMetrics(SM_CXICON), GetSystemMetrics(SM_CXSMICON));
}

/* The shell's default icon extraction: one large and one small icon, their sizes in the low and high words of the last argument, zero
   for the system's sizes; S_FALSE when the file has no icon at that index. */
HRESULT WINAPI SHDefExtractIconW(LPCWSTR file, int index, UINT flags, HICON *large, HICON *small, UINT sizes)
{
	const int large_size = LOWORD(sizes) ? LOWORD(sizes) : GetSystemMetrics(SM_CXICON);
	const int small_size = HIWORD(sizes) ? HIWORD(sizes) : GetSystemMetrics(SM_CXSMICON);
	if (!file)
		return E_INVALIDARG;
	if (large)
		*large = NULL;
	if (small)
		*small = NULL;
	if (!large && !small)
		return extract_sized(file, -1, NULL, NULL, 0, large_size, small_size) > (UINT)(index < 0 ? 0 : index) ? S_OK : S_FALSE;
	return extract_sized(file, index, large, small, 1, large_size, small_size) ? S_OK : S_FALSE;
}

UINT shell_icons(LPCWSTR file, int index, HICON *large, HICON *small, UINT count)
{
	return ExtractIconExW(file, index, large, small, count);
}

HICON WINAPI ExtractIconW(HINSTANCE instance, LPCWSTR file, UINT index)
{
	HICON icon = NULL;
	if (index == UINT_MAX)
		return (HICON)(UINT_PTR)ExtractIconExW(file, -1, NULL, NULL, 0);
	return ExtractIconExW(file, (int)index, &icon, NULL, 1) ? icon : NULL;
}

/* UI Automation's reserved values: two objects of the process that stand for a property a provider does not support and for a text
 * attribute that changes across a range. Clients compare against them by identity, so each is one object that lives as long as the
 * process does. */
static HRESULT WINAPI reserved_query(IUnknown *self, REFIID iid, void **out)
{
	if (!out)
		return E_POINTER;
	if (same_iid(iid, &IID_IUnknown)) {
		*out = self;
		return S_OK;
	}
	*out = NULL;
	return E_NOINTERFACE;
}
static ULONG WINAPI reserved_reference(IUnknown *self) { return 1; }

static const IUnknownVtbl reserved_vtbl = { reserved_query, reserved_reference, reserved_reference };
static IUnknown reserved_not_supported = { (IUnknownVtbl *)&reserved_vtbl };
static IUnknown reserved_mixed = { (IUnknownVtbl *)&reserved_vtbl };

HRESULT WINAPI UiaGetReservedNotSupportedValue(IUnknown **value)
{
	if (!value)
		return E_INVALIDARG;
	*value = &reserved_not_supported;
	return S_OK;
}

HRESULT WINAPI UiaGetReservedMixedAttributeValue(IUnknown **value)
{
	if (!value)
		return E_INVALIDARG;
	*value = &reserved_mixed;
	return S_OK;
}

/* The task allocator as an IMalloc: its memory is the memory CoTaskMemAlloc hands out. */
static HRESULT WINAPI malloc_query(IMalloc *self, REFIID iid, void **out)
{
	if (!out)
		return E_POINTER;
	if (InlineIsEqualGUID(iid, &IID_IUnknown) || InlineIsEqualGUID(iid, &IID_IMalloc)) {
		*out = self;
		return S_OK;
	}
	*out = NULL;
	return E_NOINTERFACE;
}

static ULONG WINAPI malloc_reference(IMalloc *self) { return 1; }
static void *WINAPI malloc_alloc(IMalloc *self, SIZE_T bytes) { return CoTaskMemAlloc(bytes); }
static void *WINAPI malloc_realloc(IMalloc *self, void *memory, SIZE_T bytes) { return CoTaskMemRealloc(memory, bytes); }
static void WINAPI malloc_free(IMalloc *self, void *memory) { CoTaskMemFree(memory); }
static SIZE_T WINAPI malloc_size(IMalloc *self, void *memory) { return (SIZE_T)-1; }
static int WINAPI malloc_did_alloc(IMalloc *self, void *memory) { return -1; }
static void WINAPI malloc_minimize(IMalloc *self) {}

static IMallocVtbl malloc_table = {malloc_query, malloc_reference, malloc_reference, malloc_alloc, malloc_realloc,
	malloc_free, malloc_size, malloc_did_alloc, malloc_minimize};
static IMalloc task_malloc = {&malloc_table};

HRESULT WINAPI CoGetMalloc(DWORD context, LPMALLOC *out)
{
	if (!out)
		return E_POINTER;
	if (context != MEMCTX_TASK) {
		*out = NULL;
		return E_INVALIDARG;
	}
	*out = &task_malloc;
	return S_OK;
}

/* The shell hands out the same task allocator. */
HRESULT WINAPI SHGetMalloc(LPMALLOC *out)
{
	return CoGetMalloc(MEMCTX_TASK, out);
}

/* ---- the free-threaded marshaler ----
 * CoCreateFreeThreadedMarshaler makes the object an agile object aggregates: its IMarshal hands an interface pointer to another
 * apartment of the same process as the pointer itself, so every apartment calls the object directly. The marshaled form is the
 * marshal flags and the pointer, read back by the same object's UnmarshalInterface. No other process takes COM calls here, so a
 * destination outside the process is refused. */
typedef struct {
	IUnknown inner;
	IMarshal marshal;
	IUnknown *outer;
	LONG references;
} FreeMarshaler;

typedef struct {
	DWORD flags, reserved;
	ULONGLONG pointer;
} FreeMarshalData;

static const CLSID in_process_free_marshaler = {0x0000033a, 0, 0, {0xc0, 0, 0, 0, 0, 0, 0, 0x46}};

static FreeMarshaler *free_marshaler_inner(IUnknown *self) { return CONTAINING_RECORD(self, FreeMarshaler, inner); }
static FreeMarshaler *free_marshaler(IMarshal *self) { return CONTAINING_RECORD(self, FreeMarshaler, marshal); }
static BOOL in_process(DWORD context) { return context == MSHCTX_INPROC || context == MSHCTX_CROSSCTX; }

static HRESULT WINAPI free_inner_query(IUnknown *self, REFIID iid, void **out)
{
	FreeMarshaler *marshaler = free_marshaler_inner(self);
	if (!out)
		return E_POINTER;
	if (same_iid(iid, &IID_IUnknown))
		*out = &marshaler->inner;
	else if (same_iid(iid, &IID_IMarshal))
		*out = &marshaler->marshal;
	else {
		*out = NULL;
		return E_NOINTERFACE;
	}
	IUnknown_AddRef((IUnknown *)*out);
	return S_OK;
}

static ULONG WINAPI free_inner_reference(IUnknown *self) { return InterlockedIncrement(&free_marshaler_inner(self)->references); }

static ULONG WINAPI free_inner_release(IUnknown *self)
{
	FreeMarshaler *marshaler = free_marshaler_inner(self);
	const ULONG left = InterlockedDecrement(&marshaler->references);
	if (!left)
		HeapFree(GetProcessHeap(), 0, marshaler);
	return left;
}

static IUnknownVtbl free_inner_table = {free_inner_query, free_inner_reference, free_inner_release};

static HRESULT WINAPI free_query(IMarshal *self, REFIID iid, void **out) { return IUnknown_QueryInterface(free_marshaler(self)->outer, iid, out); }
static ULONG WINAPI free_reference(IMarshal *self) { return IUnknown_AddRef(free_marshaler(self)->outer); }
static ULONG WINAPI free_release(IMarshal *self) { return IUnknown_Release(free_marshaler(self)->outer); }

static HRESULT WINAPI free_unmarshal_class(IMarshal *self, REFIID iid, void *object, DWORD context, void *reserved, DWORD flags, CLSID *out)
{
	if (!out)
		return E_POINTER;
	if (!in_process(context))
		return CO_E_NOT_SUPPORTED;
	*out = in_process_free_marshaler;
	return S_OK;
}

static HRESULT WINAPI free_size_max(IMarshal *self, REFIID iid, void *object, DWORD context, void *reserved, DWORD flags, DWORD *out)
{
	if (!out)
		return E_POINTER;
	if (!in_process(context))
		return CO_E_NOT_SUPPORTED;
	*out = sizeof(FreeMarshalData);
	return S_OK;
}

static HRESULT WINAPI free_marshal(IMarshal *self, IStream *stream, REFIID iid, void *object, DWORD context, void *reserved, DWORD flags)
{
	IUnknown *pointer;
	if (!stream || !object)
		return E_INVALIDARG;
	if (!in_process(context))
		return CO_E_NOT_SUPPORTED;
	HRESULT result = IUnknown_QueryInterface((IUnknown *)object, iid, (void **)&pointer);
	if (FAILED(result))
		return result;
	FreeMarshalData data = {flags, 0, (ULONGLONG)(ULONG_PTR)pointer};
	result = IStream_Write(stream, &data, sizeof data, NULL);
	/* A normal or table-strong marshal keeps its reference until the data is unmarshaled or released; a table-weak one keeps none. */
	if (FAILED(result) || flags == MSHLFLAGS_TABLEWEAK)
		IUnknown_Release(pointer);
	return result;
}

static HRESULT read_marshal_data(IStream *stream, FreeMarshalData *data)
{
	ULONG read = 0;
	const HRESULT result = stream ? IStream_Read(stream, data, sizeof *data, &read) : E_INVALIDARG;
	return FAILED(result) ? result : read == sizeof *data ? S_OK : STG_E_READFAULT;
}

static HRESULT WINAPI free_unmarshal(IMarshal *self, IStream *stream, REFIID iid, void **out)
{
	FreeMarshalData data;
	if (!out)
		return E_POINTER;
	*out = NULL;
	HRESULT result = read_marshal_data(stream, &data);
	if (FAILED(result))
		return result;
	IUnknown *pointer = (IUnknown *)(ULONG_PTR)data.pointer;
	result = IUnknown_QueryInterface(pointer, iid, out);
	if (data.flags == MSHLFLAGS_NORMAL)
		IUnknown_Release(pointer);
	return result;
}

static HRESULT WINAPI free_release_data(IMarshal *self, IStream *stream)
{
	FreeMarshalData data;
	const HRESULT result = read_marshal_data(stream, &data);
	if (SUCCEEDED(result) && data.flags != MSHLFLAGS_TABLEWEAK)
		IUnknown_Release((IUnknown *)(ULONG_PTR)data.pointer);
	return result;
}

static HRESULT WINAPI free_disconnect(IMarshal *self, DWORD reserved) { return S_OK; }

static IMarshalVtbl free_marshal_table = {free_query, free_reference, free_release, free_unmarshal_class, free_size_max, free_marshal,
	free_unmarshal, free_release_data, free_disconnect};

HRESULT WINAPI CoCreateFreeThreadedMarshaler(LPUNKNOWN outer, LPUNKNOWN *out)
{
	if (!out)
		return E_INVALIDARG;
	FreeMarshaler *marshaler = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof *marshaler);
	if (!marshaler) {
		*out = NULL;
		return E_OUTOFMEMORY;
	}
	marshaler->inner.lpVtbl = &free_inner_table;
	marshaler->marshal.lpVtbl = &free_marshal_table;
	marshaler->outer = outer ? outer : &marshaler->inner;
	marshaler->references = 1;
	*out = &marshaler->inner;
	return S_OK;
}

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, LPVOID reserved)
{
	if (reason == DLL_PROCESS_ATTACH)
		DisableThreadLibraryCalls(instance);
	return TRUE;
}
