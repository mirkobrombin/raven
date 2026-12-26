/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven shell component: what the system's monikers lead to, how names become monikers, and their form in a stream, which is the one the
 * documents of Office keep links in. */
#define CINTERFACE
#define COBJMACROS
#include <windows.h>
#include <ole2.h>
#include <shlwapi.h>

#include "classes.h"
#include "moniker.h"
#include "oleobject.h"

static BIND_OPTS2 options_of(IBindCtx *context)
{
	BIND_OPTS2 options = {sizeof options};
	options.grfMode = STGM_READWRITE;
	options.dwClassContext = CLSCTX_SERVER;
	IBindCtx_GetBindOptions(context, (BIND_OPTS *)&options);
	return options;
}

/* The object the running object table has under a moniker, or nothing. */
static IUnknown *running_object(IBindCtx *context, IMoniker *name)
{
	IRunningObjectTable *table;
	IUnknown *object = NULL;
	if (!name || FAILED(context ? IBindCtx_GetRunningObjectTable(context, &table) : GetRunningObjectTable(0, &table)))
		return NULL;
	if (IRunningObjectTable_GetObject(table, name, &object) != S_OK)
		object = NULL;
	IRunningObjectTable_Release(table);
	return object;
}

static HRESULT give(IUnknown *object, IBindCtx *context, REFIID iid, void **out)
{
	const HRESULT result = IUnknown_QueryInterface(object, iid, out);
	if (SUCCEEDED(result))
		IBindCtx_RegisterObjectBound(context, object);
	IUnknown_Release(object);
	return result;
}

/* The moniker with what stands to its left. */
static HRESULT joined(moniker *self, IMoniker *left, IMoniker **out)
{
	return CreateGenericComposite(left, &self->iface, out);
}

static IUnknown *running_with(moniker *self, IBindCtx *context, IMoniker *left)
{
	IMoniker *whole;
	if (FAILED(joined(self, left, &whole)))
		return NULL;
	IUnknown *object = running_object(context, whole);
	if (whole)
		IMoniker_Release(whole);
	return object;
}

/* The last part of a composite and all that comes before it, with what stands to the left of the whole. */
static HRESULT split(moniker *self, IMoniker *left, IMoniker **before, IMoniker **last)
{
	IMoniker *own;
	HRESULT result = raven_compose(self->parts, self->count - 1, &own);
	if (FAILED(result))
		return result;
	result = CreateGenericComposite(left, own, before);
	if (own)
		IMoniker_Release(own);
	*last = self->parts[self->count - 1];
	return result;
}

/* An object of the class a file belongs to reads the file itself, or the storage it is. */
static HRESULT open_file(moniker *self, IBindCtx *context, REFIID iid, void **out)
{
	const BIND_OPTS2 options = options_of(context);
	IPersistFile *file;
	IPersistStorage *stored;
	IStorage *storage;
	CLSID clsid;
	HRESULT result = GetClassFile(self->text, &clsid);
	if (FAILED(result))
		return GetFileAttributesW(self->text) == INVALID_FILE_ATTRIBUTES ? MK_E_CANTOPENFILE : result;
	result = CoCreateInstance(&clsid, NULL, options.dwClassContext, &IID_IPersistFile, (void **)&file);
	if (SUCCEEDED(result)) {
		result = IPersistFile_Load(file, self->text, options.grfMode);
		if (SUCCEEDED(result))
			return give((IUnknown *)file, context, iid, out);
		IPersistFile_Release(file);
		return result;
	}
	if (result != E_NOINTERFACE || FAILED(CoCreateInstance(&clsid, NULL, options.dwClassContext, &IID_IPersistStorage, (void **)&stored)))
		return result;
	result = StgOpenStorage(self->text, NULL, options.grfMode | STGM_SHARE_EXCLUSIVE, NULL, 0, &storage);
	if (SUCCEEDED(result)) {
		result = IPersistStorage_Load(stored, storage);
		IStorage_Release(storage);
	}
	if (SUCCEEDED(result))
		return give((IUnknown *)stored, context, iid, out);
	IPersistStorage_Release(stored);
	return result;
}

/* A file after another moniker is opened by the class that one leads to. */
static HRESULT open_file_with(moniker *self, IBindCtx *context, IMoniker *left, REFIID iid, void **out)
{
	const BIND_OPTS2 options = options_of(context);
	IClassFactory *factory;
	IPersistFile *file;
	HRESULT result = IMoniker_BindToObject(left, context, NULL, &IID_IClassFactory, (void **)&factory);
	if (FAILED(result))
		return result;
	result = IClassFactory_CreateInstance(factory, NULL, &IID_IPersistFile, (void **)&file);
	IClassFactory_Release(factory);
	if (FAILED(result))
		return result;
	result = IPersistFile_Load(file, self->text, options.grfMode);
	if (SUCCEEDED(result))
		return give((IUnknown *)file, context, iid, out);
	IPersistFile_Release(file);
	return result;
}

/* How long an item's container may take, from the deadline of the binding. */
static DWORD speed_of(IBindCtx *context)
{
	const BIND_OPTS2 options = options_of(context);
	if (!options.dwTickCountDeadline)
		return BINDSPEED_INDEFINITE;
	return options.dwTickCountDeadline > 2500 ? BINDSPEED_MODERATE : BINDSPEED_IMMEDIATE;
}

static HRESULT container_of(IBindCtx *context, IMoniker *left, IOleItemContainer **out)
{
	return left ? IMoniker_BindToObject(left, context, NULL, &IID_IOleItemContainer, (void **)out) : E_INVALIDARG;
}

static HRESULT class_object(moniker *self, IBindCtx *context, IMoniker *left, REFIID iid, void **out)
{
	const BIND_OPTS2 options = options_of(context);
	IClassActivator *activator;
	if (!left)
		return CoGetClassObject(&self->clsid, options.dwClassContext, NULL, iid, out);
	HRESULT result = IMoniker_BindToObject(left, context, NULL, &IID_IClassActivator, (void **)&activator);
	if (FAILED(result))
		return result;
	result = IClassActivator_GetClassObject(activator, &self->clsid, options.dwClassContext, options.locale, iid, out);
	IClassActivator_Release(activator);
	return result;
}

HRESULT raven_bind_object(moniker *self, IBindCtx *context, IMoniker *left, REFIID iid, void **out)
{
	IOleItemContainer *container;
	IMoniker *before, *last;
	IUnknown *object;
	HRESULT result;
	if (self->kind == KIND_FILE || self->kind == KIND_COMPOSITE || (self->kind == KIND_ITEM && left)) {
		object = running_with(self, context, left);
		if (object)
			return give(object, context, iid, out);
	}
	switch (self->kind) {
	case KIND_FILE:
		return left ? open_file_with(self, context, left, iid, out) : open_file(self, context, iid, out);
	case KIND_ITEM:
		result = container_of(context, left, &container);
		if (FAILED(result))
			return result;
		result = IOleItemContainer_GetObject(container, self->text, speed_of(context), context, iid, out);
		IOleItemContainer_Release(container);
		return result;
	case KIND_POINTER:
		return self->object ? IUnknown_QueryInterface(self->object, iid, out) : E_UNEXPECTED;
	case KIND_CLASS:
		return class_object(self, context, left, iid, out);
	case KIND_NEW: {
		const BIND_OPTS2 options = options_of(context);
		if (IsEqualIID(iid, &IID_IClassFactory))
			return class_object(self, context, NULL, iid, out);
		return CoCreateInstance(&self->clsid, NULL, options.dwClassContext, iid, out);
	}
	case KIND_COMPOSITE:
		if (!self->count)
			return E_UNEXPECTED;
		result = split(self, left, &before, &last);
		if (FAILED(result))
			return result;
		result = IMoniker_BindToObject(last, context, before, iid, out);
		if (before)
			IMoniker_Release(before);
		return result;
	default:
		return E_NOTIMPL;
	}
}

HRESULT raven_bind_storage(moniker *self, IBindCtx *context, IMoniker *left, REFIID iid, void **out)
{
	const BIND_OPTS2 options = options_of(context);
	IOleItemContainer *container;
	IMoniker *before, *last;
	HRESULT result;
	switch (self->kind) {
	case KIND_FILE:
		if (IsEqualIID(iid, &IID_IStorage))
			return StgOpenStorage(self->text, NULL, options.grfMode | (options.grfMode & 0x70 ? 0 : STGM_SHARE_EXCLUSIVE), NULL, 0, (IStorage **)out);
		if (IsEqualIID(iid, &IID_IStream))
			return SHCreateStreamOnFileEx(self->text, options.grfMode, 0, FALSE, NULL, (IStream **)out);
		return E_NOINTERFACE;
	case KIND_ITEM:
		result = container_of(context, left, &container);
		if (FAILED(result))
			return result;
		result = IOleItemContainer_GetObjectStorage(container, self->text, context, iid, out);
		IOleItemContainer_Release(container);
		return result;
	case KIND_COMPOSITE:
		if (!self->count)
			return E_UNEXPECTED;
		result = split(self, left, &before, &last);
		if (FAILED(result))
			return result;
		result = IMoniker_BindToStorage(last, context, before, iid, out);
		if (before)
			IMoniker_Release(before);
		return result;
	case KIND_ANTI:
		return E_NOTIMPL;
	default:
		return raven_bind_object(self, context, left, iid, out);
	}
}

HRESULT raven_moniker_running(moniker *self, IBindCtx *context, IMoniker *left, IMoniker *newly)
{
	if (newly)
		return IMoniker_IsEqual(&self->iface, newly);
	if (self->kind == KIND_POINTER)
		return S_OK;
	if (self->kind == KIND_ANTI || self->kind == KIND_CLASS || self->kind == KIND_NEW)
		return S_FALSE;
	IUnknown *object = running_with(self, context, left);
	if (!object)
		return S_FALSE;
	IUnknown_Release(object);
	return S_OK;
}

HRESULT raven_moniker_changed(moniker *self, IBindCtx *context, IMoniker *left, FILETIME *out)
{
	IRunningObjectTable *table;
	IMoniker *whole = NULL, *before, *last;
	WIN32_FILE_ATTRIBUTE_DATA data;
	HRESULT result = joined(self, left, &whole);
	if (SUCCEEDED(result))
		result = context ? IBindCtx_GetRunningObjectTable(context, &table) : GetRunningObjectTable(0, &table);
	if (SUCCEEDED(result)) {
		result = IRunningObjectTable_GetTimeOfLastChange(table, whole, out);
		IRunningObjectTable_Release(table);
	}
	if (whole)
		IMoniker_Release(whole);
	if (SUCCEEDED(result))
		return result;
	switch (self->kind) {
	case KIND_FILE:
		if (!GetFileAttributesExW(self->text, GetFileExInfoStandard, &data))
			return MK_E_NOOBJECT;
		*out = data.ftLastWriteTime;
		return S_OK;
	case KIND_ITEM:
		/* An item that does not run changed last when its container did. */
		return left ? IMoniker_GetTimeOfLastChange(left, context, NULL, out) : MK_E_NOTBINDABLE;
	case KIND_COMPOSITE:
		if (!self->count || FAILED(result = split(self, left, &before, &last)))
			return self->count ? result : E_UNEXPECTED;
		result = IMoniker_GetTimeOfLastChange(last, context, before, out);
		if (before)
			IMoniker_Release(before);
		return result;
	default:
		return E_NOTIMPL;
	}
}

/* --- Names. --- */

/* A class that reads the names of its objects does so in its class object, else in an object of its own. */
static HRESULT class_parser(REFCLSID clsid, IParseDisplayName **out)
{
	const HRESULT result = CoGetClassObject(clsid, CLSCTX_ALL, NULL, &IID_IParseDisplayName, (void **)out);
	return SUCCEEDED(result) ? result : CoCreateInstance(clsid, NULL, CLSCTX_ALL, &IID_IParseDisplayName, (void **)out);
}

HRESULT raven_moniker_parse(moniker *self, IBindCtx *context, IMoniker *left, LPOLESTR name, ULONG *eaten, IMoniker **out)
{
	IParseDisplayName *parser = NULL;
	CLSID clsid;
	HRESULT result = E_FAIL;
	if (self->kind == KIND_FILE && !left && SUCCEEDED(GetClassFile(self->text, &clsid)))
		result = class_parser(&clsid, &parser);
	if (FAILED(result))
		result = raven_bind_object(self, context, left, &IID_IParseDisplayName, (void **)&parser);
	if (FAILED(result))
		return result;
	result = IParseDisplayName_ParseDisplayName(parser, context, name, eaten, out);
	IParseDisplayName_Release(parser);
	return result;
}

/* Whether the name starts with a word and a colon, regardless of case; where it goes on, or nothing. */
static const WCHAR *after_word(const WCHAR *name, const WCHAR *word)
{
	for (; *word; ++name, ++word)
		if ((*name | 0x20) != *word)
			return NULL;
	return *name == ':' ? name + 1 : NULL;
}

/* A class written with its braces or without them, which ends before a colon, a "!" or the end of the text. */
static const WCHAR *class_at(const WCHAR *text, CLSID *clsid)
{
	WCHAR buffer[64];
	int length = 0;
	const BOOL bare = *text != '{';
	if (bare)
		buffer[length++] = '{';
	for (const int size = bare ? 37 : 38; *text && *text != ':' && *text != '!' && length < size; ++text)
		buffer[length++] = *text;
	if (bare)
		buffer[length++] = '}';
	buffer[length] = 0;
	return SUCCEEDED(CLSIDFromString(buffer, clsid)) ? text : NULL;
}

/* The names the system reads itself: "clsid:" for a class, "new:" for a new object of it, and "Elevation:Administrator!new:", which asks
 * for the rights a program already has here. The name of a class ends with a colon. What stands between the class and the colon is kept
 * with the moniker when a semicolon begins it, and dropped otherwise. */
static HRESULT system_name(const WCHAR *name, ULONG *eaten, IMoniker **out)
{
	const WCHAR *at = after_word(name, L"elevation"), *text;
	BOOL makes_new = FALSE;
	CLSID clsid;
	if (at) {
		while (*at && *at != '!')
			++at;
		at += *at == '!';
	} else {
		at = name;
	}
	text = after_word(at, L"new");
	if (text)
		makes_new = TRUE;
	else
		text = after_word(at, L"clsid");
	if (!text)
		return S_FALSE;
	at = class_at(text, &clsid);
	if (!at)
		return MK_E_SYNTAX;
	WCHAR *extra = NULL;
	int length = 0;
	while (at[length] && at[length] != ':' && at[length] != '!')
		++length;
	if (*at == ';') {
		extra = HeapAlloc(GetProcessHeap(), 0, (length + 1) * sizeof(WCHAR));
		if (!extra)
			return E_OUTOFMEMORY;
		lstrcpynW(extra, at, length + 1);
	}
	at += length;
	at += *at == ':';
	*eaten = (ULONG)(at - name);
	const HRESULT result = raven_new_moniker(makes_new ? KIND_NEW : KIND_CLASS, NULL, extra, &clsid, NULL, out);
	HeapFree(GetProcessHeap(), 0, extra);
	return result;
}

/* "ProgID:rest": the class of the identifier reads the whole name. */
static HRESULT named_by_class(IBindCtx *context, LPCOLESTR name, ULONG *eaten, IMoniker **out)
{
	const WCHAR *start = name + (*name == '@');
	WCHAR identifier[64];
	IParseDisplayName *parser;
	CLSID clsid;
	int length = 0;
	while (start[length] && start[length] != ':' && start[length] != '!' && start[length] != '\\' && length < 63) {
		identifier[length] = start[length];
		++length;
	}
	identifier[length] = 0;
	/* One letter and a colon is a drive. */
	if (length < 2 || (start[length] != ':' && start == name))
		return MK_E_SYNTAX;
	HRESULT result = CLSIDFromProgID(identifier, &clsid);
	if (FAILED(result))
		return start == name ? MK_E_SYNTAX : result;
	result = class_parser(&clsid, &parser);
	if (FAILED(result))
		return result;
	result = IParseDisplayName_ParseDisplayName(parser, context, (LPOLESTR)name, eaten, out);
	IParseDisplayName_Release(parser);
	return result;
}

/* The longest start of the name that is a file, or a path an object runs under. */
static HRESULT named_by_file(IBindCtx *context, LPCOLESTR name, ULONG *eaten, IMoniker **out)
{
	WCHAR path[MAX_PATH], full[MAX_PATH];
	int length = lstrlenW(name);
	if (length >= MAX_PATH)
		return MK_E_SYNTAX;
	lstrcpyW(path, name);
	while (length) {
		const DWORD size = GetFullPathNameW(path, MAX_PATH, full, NULL);
		if (size && size < MAX_PATH && SUCCEEDED(CreateFileMoniker(full, out))) {
			IUnknown *object = running_object(context, *out);
			if (object)
				IUnknown_Release(object);
			/* A folder is what the name stands for only when nothing follows it. */
			const DWORD kind = GetFileAttributesW(full);
			if (object || (kind != INVALID_FILE_ATTRIBUTES && (!(kind & FILE_ATTRIBUTE_DIRECTORY) || !name[length]))) {
				*eaten = (ULONG)length;
				return S_OK;
			}
			IMoniker_Release(*out);
			*out = NULL;
		}
		while (length && path[--length] != '!' && path[length] != '\\' && path[length] != '/')
			;
		path[length] = 0;
	}
	return name[0] == '\\' || (name[0] && name[1] == ':') ? MK_E_CANTOPENFILE : MK_E_SYNTAX;
}

HRESULT WINAPI MkParseDisplayName(LPBC context, LPCOLESTR name, ULONG *eaten, LPMONIKER *out)
{
	IMoniker *whole = NULL, *next, *longer;
	ULONG part = 0;
	if (!context || !name || !*name || !eaten || !out)
		return E_INVALIDARG;
	*out = NULL;
	*eaten = 0;
	HRESULT result = system_name(name, eaten, &whole);
	/* An identifier after "@" cannot be a file. */
	if (result == S_FALSE && FAILED(result = named_by_class(context, name, eaten, &whole)) && *name != '@')
		result = named_by_file(context, name, eaten, &whole);
	/* What a moniker leads to reads the rest of the name. */
	while (SUCCEEDED(result) && name[*eaten]) {
		result = IMoniker_ParseDisplayName(whole, context, NULL, (LPOLESTR)name + *eaten, &part, &next);
		if (FAILED(result) || !part)
			break;
		*eaten += part;
		result = CreateGenericComposite(whole, next, &longer);
		if (next)
			IMoniker_Release(next);
		if (SUCCEEDED(result)) {
			IMoniker_Release(whole);
			whole = longer;
		}
	}
	if (FAILED(result) && whole) {
		IMoniker_Release(whole);
		whole = NULL;
	}
	*out = whole;
	return result;
}

HRESULT WINAPI CoGetObject(LPCWSTR name, BIND_OPTS *options, REFIID iid, void **out)
{
	IBindCtx *context;
	IMoniker *found;
	ULONG eaten;
	if (!name || !out)
		return E_INVALIDARG;
	*out = NULL;
	HRESULT result = CreateBindCtx(0, &context);
	if (FAILED(result))
		return result;
	if (options)
		result = IBindCtx_SetBindOptions(context, options);
	if (SUCCEEDED(result))
		result = MkParseDisplayName(context, name, &eaten, &found);
	if (SUCCEEDED(result)) {
		result = IMoniker_BindToObject(found, context, NULL, iid, out);
		IMoniker_Release(found);
	}
	IBindCtx_Release(context);
	return result;
}

/* --- Streams. --- */

/* A text in the code page, with its end, and whether that says all of it. */
static char *narrowed(const WCHAR *text, ULONG *size, BOOL *whole)
{
	BOOL replaced = FALSE;
	const int needed = WideCharToMultiByte(CP_ACP, 0, text, -1, NULL, 0, NULL, NULL);
	char *narrow = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, needed + 1);
	if (narrow)
		WideCharToMultiByte(CP_ACP, 0, text, -1, narrow, needed, NULL, &replaced);
	*size = (ULONG)needed;
	*whole = !replaced;
	return narrow;
}

static WCHAR *widened(const char *text)
{
	const int needed = MultiByteToWideChar(CP_ACP, 0, text, -1, NULL, 0);
	WCHAR *wide = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, (needed + 1) * sizeof(WCHAR));
	if (wide)
		MultiByteToWideChar(CP_ACP, 0, text, -1, wide, needed);
	return wide;
}

/* A block of a size the stream names, with two zeros after it; nothing for a size no text has. */
static BYTE *read_block(IStream *stream, ULONG size)
{
	BYTE *block = size <= 0x20000 ? HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, size + 2) : NULL;
	if (block && size && FAILED(raven_read(stream, block, size))) {
		HeapFree(GetProcessHeap(), 0, block);
		block = NULL;
	}
	return block;
}

/* The path without the folders it goes up, which are counted, in the code page; then a mark, and the path again in Unicode when the code
 * page lacks a character of it. */
static HRESULT save_file(const moniker *self, IStream *stream)
{
	static const WORD mark[12] = {0xffff, 0xdead};
	const WCHAR *path = self->text;
	const WORD characters = 3;
	WORD up = 0;
	ULONG size, bytes, total;
	BOOL whole;
	for (; path[0] == '.' && path[1] == '.' && path[2] == '\\'; path += 3)
		++up;
	char *narrow = narrowed(path, &size, &whole);
	if (!narrow)
		return E_OUTOFMEMORY;
	bytes = (ULONG)lstrlenW(path) * sizeof(WCHAR);
	total = whole ? 0 : bytes + 6;
	HRESULT result = raven_write(stream, &up, 2);
	if (SUCCEEDED(result))
		result = raven_write(stream, &size, 4);
	if (SUCCEEDED(result))
		result = raven_write(stream, narrow, size);
	if (SUCCEEDED(result))
		result = raven_write(stream, mark, sizeof mark);
	if (SUCCEEDED(result))
		result = raven_write(stream, &total, 4);
	if (SUCCEEDED(result) && total) {
		result = raven_write(stream, &bytes, 4);
		if (SUCCEEDED(result))
			result = raven_write(stream, &characters, 2);
		if (SUCCEEDED(result))
			result = raven_write(stream, path, bytes);
	}
	HeapFree(GetProcessHeap(), 0, narrow);
	return result;
}

static HRESULT load_file(moniker *self, IStream *stream)
{
	BYTE mark[24], *narrow;
	WCHAR *path;
	WORD up, characters;
	ULONG size, total, bytes = 0;
	HRESULT result = raven_read(stream, &up, 2);
	if (SUCCEEDED(result))
		result = raven_read(stream, &size, 4);
	if (FAILED(result))
		return result;
	narrow = read_block(stream, size);
	if (!narrow)
		return STG_E_READFAULT;
	path = widened((const char *)narrow);
	HeapFree(GetProcessHeap(), 0, narrow);
	result = path ? raven_read(stream, mark, sizeof mark) : E_OUTOFMEMORY;
	if (SUCCEEDED(result))
		result = raven_read(stream, &total, 4);
	if (SUCCEEDED(result) && total) {
		HeapFree(GetProcessHeap(), 0, path);
		path = NULL;
		result = raven_read(stream, &bytes, 4);
		if (SUCCEEDED(result))
			result = raven_read(stream, &characters, 2);
		if (SUCCEEDED(result) && !(path = (WCHAR *)read_block(stream, bytes)))
			result = STG_E_READFAULT;
	}
	if (SUCCEEDED(result)) {
		WCHAR *text = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, (up * 3 + lstrlenW(path) + 1) * sizeof(WCHAR));
		int at;
		for (at = 0; text && at < up; ++at)
			CopyMemory(text + at * 3, L"..\\", 3 * sizeof(WCHAR));
		if (text) {
			lstrcatW(text, path);
			HeapFree(GetProcessHeap(), 0, self->text);
			self->text = text;
		} else {
			result = E_OUTOFMEMORY;
		}
	}
	HeapFree(GetProcessHeap(), 0, path);
	return result;
}

/* Each text of an item: its size, the text in the code page, and in Unicode after it when that says more. */
static HRESULT save_text(const WCHAR *text, IStream *stream)
{
	ULONG size;
	BOOL whole;
	char *narrow = narrowed(text, &size, &whole);
	if (!narrow)
		return E_OUTOFMEMORY;
	const ULONG bytes = whole ? 0 : (ULONG)lstrlenW(text) * sizeof(WCHAR), total = size + bytes;
	HRESULT result = raven_write(stream, &total, 4);
	if (SUCCEEDED(result))
		result = raven_write(stream, narrow, size);
	if (SUCCEEDED(result))
		result = raven_write(stream, text, bytes);
	HeapFree(GetProcessHeap(), 0, narrow);
	return result;
}

static HRESULT load_text(WCHAR **text, IStream *stream)
{
	ULONG total;
	const HRESULT result = raven_read(stream, &total, 4);
	if (FAILED(result))
		return result;
	BYTE *block = read_block(stream, total);
	if (!block)
		return STG_E_READFAULT;
	const ULONG size = (ULONG)lstrlenA((const char *)block) + 1;
	WCHAR *wide = NULL;
	if (total > size) {
		wide = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, total - size + sizeof(WCHAR));
		if (wide)
			CopyMemory(wide, block + size, (total - size) & ~1u);
	} else {
		wide = widened((const char *)block);
	}
	HeapFree(GetProcessHeap(), 0, block);
	if (!wide)
		return E_OUTOFMEMORY;
	HeapFree(GetProcessHeap(), 0, *text);
	*text = wide;
	return S_OK;
}

HRESULT raven_moniker_save(moniker *self, IStream *stream)
{
	const ULONG one = 1, none = 0;
	ULONG index, count;
	HRESULT result;
	switch (self->kind) {
	case KIND_FILE:
		return save_file(self, stream);
	case KIND_ITEM:
		result = save_text(self->delimiter, stream);
		return SUCCEEDED(result) ? save_text(self->text, stream) : result;
	case KIND_ANTI:
		return raven_write(stream, &one, 4);
	case KIND_CLASS:
	case KIND_NEW:
		result = raven_write(stream, &self->clsid, sizeof self->clsid);
		if (FAILED(result) || !*self->text)
			return SUCCEEDED(result) ? raven_write(stream, &none, 4) : result;
		count = (ULONG)(lstrlenW(self->text) + 1) * sizeof(WCHAR);
		result = raven_write(stream, &count, 4);
		return SUCCEEDED(result) ? raven_write(stream, self->text, count) : result;
	case KIND_COMPOSITE:
		result = raven_write(stream, &self->count, 4);
		for (index = 0; SUCCEEDED(result) && index < self->count; ++index)
			result = OleSaveToStream((IPersistStream *)self->parts[index], stream);
		return result;
	default:
		return E_NOTIMPL;
	}
}

HRESULT raven_moniker_load(moniker *self, IStream *stream)
{
	IMoniker **parts;
	WCHAR *extra;
	ULONG count;
	HRESULT result;
	switch (self->kind) {
	case KIND_FILE:
		return load_file(self, stream);
	case KIND_ITEM:
		result = load_text(&self->delimiter, stream);
		return SUCCEEDED(result) ? load_text(&self->text, stream) : result;
	case KIND_ANTI:
		return raven_read(stream, &count, 4);
	case KIND_CLASS:
	case KIND_NEW:
		result = raven_read(stream, &self->clsid, sizeof self->clsid);
		if (SUCCEEDED(result))
			result = raven_read(stream, &count, 4);
		if (FAILED(result) || !count)
			return result;
		extra = (WCHAR *)read_block(stream, count);
		if (!extra)
			return E_UNEXPECTED;
		HeapFree(GetProcessHeap(), 0, self->text);
		self->text = extra;
		return S_OK;
	case KIND_COMPOSITE:
		result = raven_read(stream, &count, 4);
		if (FAILED(result) || self->count || !count || count > 1024)
			return FAILED(result) ? result : E_UNEXPECTED;
		parts = HeapAlloc(GetProcessHeap(), 0, count * sizeof *parts);
		if (!parts)
			return E_OUTOFMEMORY;
		HeapFree(GetProcessHeap(), 0, self->parts);
		self->parts = parts;
		while (SUCCEEDED(result) && self->count < count) {
			result = OleLoadFromStream(stream, &IID_IMoniker, (void **)&parts[self->count]);
			if (SUCCEEDED(result) && raven_moniker_of(parts[self->count++]) && raven_moniker_of(parts[self->count - 1])->kind == KIND_COMPOSITE)
				result = E_UNEXPECTED;
		}
		return result;
	default:
		return E_NOTIMPL;
	}
}
