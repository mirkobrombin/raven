/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven dmime component: the loader, which finds the files of music by their names and identities and keeps what it has read, and containers. */
#include "track.h"

typedef struct {
	DMUS_OBJECTDESC about;
	/* Once it is read, while the cache of its class is on. */
	IDirectMusicObject *object;
} entry;

/* What a program has said about a class. */
typedef struct {
	GUID identity;
	BOOL uncached;
	WCHAR folder[MAX_PATH];
} class_rule;

typedef struct {
	thing thing;
	CRITICAL_SECTION lock;
	entry *entries;
	DWORD count;
	class_rule *rules;
	DWORD rule_count;
} loader;

static loader *of_loader(IDirectMusicLoader8 *self) { return (loader *)self; }

/* ---- what is known ---- */

static BOOL fits(const DMUS_OBJECTDESC *one, const DMUS_OBJECTDESC *wanted)
{
	const DWORD both = one->dwValidData & wanted->dwValidData;
	if (both & DMUS_OBJ_OBJECT)
		return same(&one->guidObject, &wanted->guidObject);
	if (both & DMUS_OBJ_CLASS && !same(&one->guidClass, &wanted->guidClass))
		return FALSE;
	if (both & DMUS_OBJ_MEMORY)
		return one->pbMemData == wanted->pbMemData && one->llMemLength == wanted->llMemLength;
	if (both & DMUS_OBJ_STREAM)
		return one->pStream == wanted->pStream;
	if (both & DMUS_OBJ_FILENAME)
		return !lstrcmpiW(one->wszFileName, wanted->wszFileName);
	if (both & DMUS_OBJ_NAME)
		return !lstrcmpW(one->wszName, wanted->wszName) && (!(both & DMUS_OBJ_CATEGORY) || !lstrcmpW(one->wszCategory, wanted->wszCategory));
	return FALSE;
}

static entry *find_entry(loader *self, const DMUS_OBJECTDESC *wanted)
{
	DWORD index;
	for (index = 0; index < self->count; ++index)
		if (fits(&self->entries[index].about, wanted))
			return &self->entries[index];
	return NULL;
}

static entry *add_entry(loader *self, const DMUS_OBJECTDESC *about)
{
	entry *const grown = self->entries ? LocalReAlloc(self->entries, (self->count + 1) * sizeof *grown, LMEM_MOVEABLE) : LocalAlloc(LMEM_FIXED, sizeof *grown);
	if (!grown)
		return NULL;
	self->entries = grown;
	memset(&grown[self->count], 0, sizeof *grown);
	memcpy(&grown[self->count].about, about, min(about->dwSize, (DWORD)sizeof *about));
	grown[self->count].about.dwSize = sizeof *about;
	if (about->dwValidData & DMUS_OBJ_STREAM && about->pStream)
		IStream_AddRef(about->pStream);
	return &grown[self->count++];
}

static void drop_entry(entry *entry)
{
	if (entry->object)
		IDirectMusicObject_Release(entry->object);
	if (entry->about.dwValidData & DMUS_OBJ_STREAM && entry->about.pStream)
		IStream_Release(entry->about.pStream);
}

/* Adds what one description knows to another one. */
static void merge(DMUS_OBJECTDESC *into, const DMUS_OBJECTDESC *from)
{
	const DWORD more = from->dwValidData & ~into->dwValidData;
	if (more & DMUS_OBJ_OBJECT)
		into->guidObject = from->guidObject;
	if (more & DMUS_OBJ_CLASS)
		into->guidClass = from->guidClass;
	if (more & DMUS_OBJ_NAME)
		lstrcpyW(into->wszName, from->wszName);
	if (more & DMUS_OBJ_CATEGORY)
		lstrcpyW(into->wszCategory, from->wszCategory);
	if (more & DMUS_OBJ_FILENAME) {
		lstrcpyW(into->wszFileName, from->wszFileName);
		into->dwValidData |= from->dwValidData & DMUS_OBJ_FULLPATH;
	}
	if (more & DMUS_OBJ_VERSION)
		into->vVersion = from->vVersion;
	if (more & DMUS_OBJ_DATE)
		into->ftDate = from->ftDate;
	if (more & DMUS_OBJ_MEMORY) {
		into->pbMemData = from->pbMemData;
		into->llMemLength = from->llMemLength;
	}
	if (more & DMUS_OBJ_STREAM && from->pStream) {
		into->pStream = from->pStream;
		IStream_AddRef(into->pStream);
	}
	into->dwValidData |= more & ~DMUS_OBJ_FULLPATH;
}

/* ---- classes ---- */

static class_rule *rule_of(loader *self, REFGUID identity, BOOL add)
{
	class_rule *grown;
	DWORD index;
	for (index = 0; index < self->rule_count; ++index)
		if (same(&self->rules[index].identity, identity))
			return &self->rules[index];
	if (!add)
		return NULL;
	grown = self->rules ? LocalReAlloc(self->rules, (self->rule_count + 1) * sizeof *grown, LMEM_MOVEABLE) : LocalAlloc(LMEM_FIXED, sizeof *grown);
	if (!grown)
		return NULL;
	self->rules = grown;
	memset(&grown[self->rule_count], 0, sizeof *grown);
	grown[self->rule_count].identity = *identity;
	return &grown[self->rule_count++];
}

static BOOL is_cached(loader *self, REFGUID identity)
{
	const class_rule *const all = rule_of(self, &GUID_DirectMusicAllTypes, FALSE), *const own = rule_of(self, identity, FALSE);
	return own ? !own->uncached : !all || !all->uncached;
}

/* ---- reading ---- */

static BYTE *read_file(const WCHAR *path, DWORD *size)
{
	const HANDLE file = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
	BYTE *data = NULL;
	if (file == INVALID_HANDLE_VALUE)
		return NULL;
	*size = GetFileSize(file, NULL);
	if (*size != INVALID_FILE_SIZE && (data = LocalAlloc(LMEM_FIXED, (SIZE_T)*size + 1)) && !ReadFile(file, data, *size, size, NULL)) {
		LocalFree(data);
		data = NULL;
	}
	CloseHandle(file);
	return data;
}

static BYTE *read_from(const WCHAR *folder, const WCHAR *name, DWORD *size)
{
	WCHAR path[MAX_PATH * 2];
	const int length = lstrlenW(folder);
	if (length + lstrlenW(name) + 2 > MAX_PATH * 2)
		return NULL;
	lstrcpyW(path, folder);
	if (length && folder[length - 1] != '\\' && folder[length - 1] != '/')
		lstrcatW(path, L"\\");
	lstrcatW(path, name);
	return read_file(path, size);
}

/* A name without a full path is looked for in the folder of its class, then in that of all, and then where the program is. */
static BYTE *find_file(loader *self, const DMUS_OBJECTDESC *about, DWORD *size)
{
	const WCHAR *const name = about->wszFileName;
	const class_rule *const own = rule_of(self, &about->guidClass, FALSE), *const all = rule_of(self, &GUID_DirectMusicAllTypes, FALSE);
	BYTE *data = NULL;
	if (about->dwValidData & DMUS_OBJ_FULLPATH || (name[0] && name[1] == ':') || name[0] == '\\')
		return read_file(name, size);
	if (own && own->folder[0])
		data = read_from(own->folder, name, size);
	if (!data && all && all->folder[0])
		data = read_from(all->folder, name, size);
	return data ? data : read_file(name, size);
}

static BYTE *read_stream(IStream *stream, DWORD *size)
{
	const LARGE_INTEGER none = {.QuadPart = 0};
	ULARGE_INTEGER here;
	STATSTG stat;
	BYTE *data;
	if (FAILED(IStream_Stat(stream, &stat, STATFLAG_NONAME)) || FAILED(IStream_Seek(stream, none, STREAM_SEEK_CUR, &here)) ||
		stat.cbSize.QuadPart < here.QuadPart || stat.cbSize.QuadPart - here.QuadPart > 0x7fffffff)
		return NULL;
	*size = (DWORD)(stat.cbSize.QuadPart - here.QuadPart);
	if (!(data = LocalAlloc(LMEM_FIXED, (SIZE_T)*size + 1)))
		return NULL;
	if (FAILED(IStream_Read(stream, data, *size, size))) {
		LocalFree(data);
		return NULL;
	}
	return data;
}

static HRESULT open_data(loader *self, const DMUS_OBJECTDESC *about, IStream **out)
{
	BYTE *data = NULL;
	DWORD size = 0;
	HRESULT status;
	if (about->dwValidData & DMUS_OBJ_MEMORY && about->pbMemData)
		return new_stream(about->pbMemData, (DWORD)about->llMemLength, (IDirectMusicLoader *)self, out);
	if (about->dwValidData & DMUS_OBJ_STREAM && about->pStream)
		data = read_stream(about->pStream, &size);
	else if (about->dwValidData & DMUS_OBJ_FILENAME)
		data = find_file(self, about, &size);
	else
		return DMUS_E_LOADER_NOFILENAME;
	if (!data)
		return DMUS_E_LOADER_FAILEDOPEN;
	status = new_stream(data, size, (IDirectMusicLoader *)self, out);
	LocalFree(data);
	return status;
}

static HRESULT new_object(REFCLSID identity, IDirectMusicObject **out)
{
	const HRESULT status = make(identity, &IID_IDirectMusicObject, (void **)out);
	return SUCCEEDED(status) ? status : CoCreateInstance(identity, NULL, CLSCTX_INPROC_SERVER, &IID_IDirectMusicObject, (void **)out);
}

/* ---- IDirectMusicLoader8 ---- */

static HRESULT WINAPI loader_get(IDirectMusicLoader8 *face, DMUS_OBJECTDESC *wanted, REFIID iid, void **out)
{
	loader *const self = of_loader(face);
	DMUS_OBJECTDESC about = {.dwSize = sizeof about};
	IDirectMusicObject *object = NULL;
	IPersistStream *persist;
	IStream *stream;
	entry *found;
	HRESULT status;
	if (!wanted || !iid || !out)
		return E_POINTER;
	*out = NULL;
	memcpy(&about, wanted, min(wanted->dwSize, (DWORD)sizeof about));
	about.dwSize = sizeof about;
	about.dwValidData &= ~DMUS_OBJ_LOADED;
	if (about.dwValidData & DMUS_OBJ_STREAM && about.pStream)
		IStream_AddRef(about.pStream);
	EnterCriticalSection(&self->lock);
	if ((found = find_entry(self, wanted))) {
		if (found->object) {
			status = IDirectMusicObject_QueryInterface(found->object, iid, out);
			goto end;
		}
		merge(&about, &found->about);
	}
	if ((about.dwValidData & DMUS_OBJ_OBJECT && same(&about.guidObject, &GUID_DefaultGMCollection)) ||
		(about.dwValidData & DMUS_OBJ_FILENAME && !lstrcmpiW(about.wszFileName, L"gm.dls"))) {
		IDirectMusicCollection *collection;
		if (SUCCEEDED(status = default_collection(&collection))) {
			status = IDirectMusicCollection_QueryInterface(collection, &IID_IDirectMusicObject, (void **)&object);
			IDirectMusicCollection_Release(collection);
		}
		if (FAILED(status))
			goto end;
		about.guidObject = GUID_DefaultGMCollection;
		about.guidClass = CLSID_DirectMusicCollection;
		about.dwValidData |= DMUS_OBJ_OBJECT | DMUS_OBJ_CLASS;
	} else {
		if (!(about.dwValidData & DMUS_OBJ_CLASS)) {
			status = DMUS_E_LOADER_NOCLASSID;
			goto end;
		}
		if (FAILED(status = open_data(self, &about, &stream)))
			goto end;
		if (SUCCEEDED(status = new_object(&about.guidClass, &object))) {
			IDirectMusicObject_SetDescriptor(object, &about);
			if (SUCCEEDED(status = IDirectMusicObject_QueryInterface(object, &IID_IPersistStream, (void **)&persist))) {
				status = IPersistStream_Load(persist, stream);
				IPersistStream_Release(persist);
			}
		} else {
			status = DMUS_E_LOADER_FAILEDCREATE;
		}
		IStream_Release(stream);
		if (FAILED(status)) {
			if (object)
				IDirectMusicObject_Release(object);
			goto end;
		}
	}
	/* What the file says about itself makes it known by its identity too. */
	if (is_cached(self, &about.guidClass)) {
		DMUS_OBJECTDESC own = {.dwSize = sizeof own};
		found = find_entry(self, wanted);
		if (!found)
			found = add_entry(self, &about);
		if (found) {
			if (SUCCEEDED(IDirectMusicObject_GetDescriptor(object, &own))) {
				own.dwValidData &= ~(DMUS_OBJ_MEMORY | DMUS_OBJ_STREAM | DMUS_OBJ_LOADED);
				merge(&found->about, &own);
			}
			found->object = object;
			IDirectMusicObject_AddRef(found->object);
		}
	}
	{
		const HRESULT handed = IDirectMusicObject_QueryInterface(object, iid, out);
		if (FAILED(handed))
			status = handed;
	}
	IDirectMusicObject_Release(object);
end:
	LeaveCriticalSection(&self->lock);
	if (about.dwValidData & DMUS_OBJ_STREAM && about.pStream)
		IStream_Release(about.pStream);
	return status;
}

/* Has an object of the class of a file read what the file says about itself. */
static void describe(loader *self, DMUS_OBJECTDESC *about)
{
	DMUS_OBJECTDESC own = {.dwSize = sizeof own};
	IDirectMusicObject *object;
	IStream *stream;
	if (!(about->dwValidData & DMUS_OBJ_CLASS) || about->dwValidData & DMUS_OBJ_STREAM || FAILED(open_data(self, about, &stream)))
		return;
	if (SUCCEEDED(new_object(&about->guidClass, &object))) {
		if (SUCCEEDED(IDirectMusicObject_ParseDescriptor(object, stream, &own))) {
			own.dwValidData &= ~(DMUS_OBJ_MEMORY | DMUS_OBJ_STREAM | DMUS_OBJ_LOADED);
			merge(about, &own);
		}
		IDirectMusicObject_Release(object);
	}
	IStream_Release(stream);
}

static HRESULT WINAPI loader_set(IDirectMusicLoader8 *face, DMUS_OBJECTDESC *given)
{
	loader *const self = of_loader(face);
	DMUS_OBJECTDESC about = {.dwSize = sizeof about};
	entry *found;
	HRESULT status = S_OK;
	if (!given)
		return E_POINTER;
	memcpy(&about, given, min(given->dwSize, (DWORD)sizeof about));
	about.dwSize = sizeof about;
	EnterCriticalSection(&self->lock);
	describe(self, &about);
	if ((found = find_entry(self, &about))) {
		/* New data takes the place of the old. */
		if (about.dwValidData & DMUS_OBJ_MEMORY)
			found->about.dwValidData &= ~DMUS_OBJ_MEMORY;
		merge(&found->about, &about);
	} else if (!add_entry(self, &about)) {
		status = E_OUTOFMEMORY;
	}
	LeaveCriticalSection(&self->lock);
	return status;
}

static HRESULT WINAPI loader_folder(IDirectMusicLoader8 *face, REFGUID identity, WCHAR *folder, BOOL clear)
{
	loader *const self = of_loader(face);
	const DWORD kind = folder ? GetFileAttributesW(folder) : INVALID_FILE_ATTRIBUTES;
	class_rule *rule;
	DWORD index;
	HRESULT status = S_OK;
	if (!identity || !folder)
		return E_POINTER;
	if (kind == INVALID_FILE_ATTRIBUTES || !(kind & FILE_ATTRIBUTE_DIRECTORY) || lstrlenW(folder) >= MAX_PATH)
		return DMUS_E_LOADER_BADPATH;
	EnterCriticalSection(&self->lock);
	if (!(rule = rule_of(self, identity, TRUE)))
		status = E_OUTOFMEMORY;
	else if (!lstrcmpiW(rule->folder, folder))
		status = S_FALSE;
	else
		lstrcpyW(rule->folder, folder);
	for (index = self->count; clear && index--;)
		if (!self->entries[index].object && (same(identity, &GUID_DirectMusicAllTypes) || same(identity, &self->entries[index].about.guidClass)) &&
			self->entries[index].about.dwValidData & DMUS_OBJ_FILENAME) {
			drop_entry(&self->entries[index]);
			self->entries[index] = self->entries[--self->count];
		}
	LeaveCriticalSection(&self->lock);
	return status;
}

static HRESULT WINAPI loader_scan(IDirectMusicLoader8 *face, REFGUID identity, WCHAR *extension, WCHAR *notes)
{
	loader *const self = of_loader(face);
	const class_rule *rule;
	WCHAR pattern[MAX_PATH + 16];
	WIN32_FIND_DATAW file;
	HANDLE search;
	HRESULT status = S_FALSE;
	(void)notes;
	if (!identity || !extension)
		return E_POINTER;
	if (same(identity, &GUID_DirectMusicAllTypes))
		return REGDB_E_CLASSNOTREG;
	EnterCriticalSection(&self->lock);
	rule = rule_of(self, identity, FALSE);
	if (!rule || !rule->folder[0])
		rule = rule_of(self, &GUID_DirectMusicAllTypes, FALSE);
	lstrcpyW(pattern, rule && rule->folder[0] ? rule->folder : L".");
	lstrcatW(pattern, L"\\*.");
	lstrcpynW(pattern + lstrlenW(pattern), extension, 12);
	if ((search = FindFirstFileW(pattern, &file)) != INVALID_HANDLE_VALUE) {
		do {
			DMUS_OBJECTDESC about = {.dwSize = sizeof about, .dwValidData = DMUS_OBJ_CLASS | DMUS_OBJ_FILENAME | DMUS_OBJ_DATE};
			if (file.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
				continue;
			about.guidClass = *identity;
			about.ftDate = file.ftLastWriteTime;
			lstrcpynW(about.wszFileName, file.cFileName, DMUS_MAX_FILENAME);
			describe(self, &about);
			if (find_entry(self, &about) || add_entry(self, &about))
				status = S_OK;
		} while (FindNextFileW(search, &file));
		FindClose(search);
	}
	LeaveCriticalSection(&self->lock);
	return status;
}

static HRESULT WINAPI loader_cache(IDirectMusicLoader8 *face, IDirectMusicObject *object)
{
	loader *const self = of_loader(face);
	DMUS_OBJECTDESC about = {.dwSize = sizeof about};
	entry *found;
	HRESULT status;
	if (!object)
		return E_POINTER;
	if (FAILED(status = IDirectMusicObject_GetDescriptor(object, &about)))
		return status;
	about.dwValidData &= ~(DMUS_OBJ_MEMORY | DMUS_OBJ_STREAM);
	EnterCriticalSection(&self->lock);
	found = find_entry(self, &about);
	if (found && found->object) {
		status = found->object == object ? S_FALSE : DMUS_E_ALREADY_LOADED;
	} else if (!found && !(found = add_entry(self, &about))) {
		status = E_OUTOFMEMORY;
	} else {
		merge(&found->about, &about);
		found->object = object;
		IDirectMusicObject_AddRef(found->object);
	}
	LeaveCriticalSection(&self->lock);
	return status;
}

static HRESULT WINAPI loader_release_unknown(IDirectMusicLoader8 *face, IUnknown *given)
{
	loader *const self = of_loader(face);
	IDirectMusicObject *object;
	HRESULT status = S_FALSE;
	DWORD index;
	if (!given)
		return E_POINTER;
	if (FAILED(IUnknown_QueryInterface(given, &IID_IDirectMusicObject, (void **)&object)))
		return E_INVALIDARG;
	EnterCriticalSection(&self->lock);
	for (index = 0; index < self->count; ++index)
		if (self->entries[index].object == object) {
			self->entries[index].object = NULL;
			IDirectMusicObject_Release(object);
			status = S_OK;
			break;
		}
	LeaveCriticalSection(&self->lock);
	IDirectMusicObject_Release(object);
	return status;
}

static HRESULT WINAPI loader_release_object(IDirectMusicLoader8 *self, IDirectMusicObject *object)
{
	return loader_release_unknown(self, (IUnknown *)object);
}

static HRESULT WINAPI loader_clear(IDirectMusicLoader8 *face, REFGUID identity)
{
	loader *const self = of_loader(face);
	DWORD index;
	if (!identity)
		return E_POINTER;
	EnterCriticalSection(&self->lock);
	for (index = 0; index < self->count; ++index) {
		entry *const one = &self->entries[index];
		if (!one->object || (!same(identity, &GUID_DirectMusicAllTypes) && !same(identity, &one->about.guidClass)))
			continue;
		IDirectMusicObject_Release(one->object);
		one->object = NULL;
	}
	LeaveCriticalSection(&self->lock);
	return S_OK;
}

static HRESULT WINAPI loader_enable(IDirectMusicLoader8 *face, REFGUID identity, BOOL on)
{
	loader *const self = of_loader(face);
	class_rule *rule;
	HRESULT status = S_OK;
	if (!identity)
		return E_POINTER;
	EnterCriticalSection(&self->lock);
	if (is_cached(self, identity) == !!on)
		status = S_FALSE;
	else if ((rule = rule_of(self, identity, TRUE)))
		rule->uncached = !on;
	else
		status = E_OUTOFMEMORY;
	if (same(identity, &GUID_DirectMusicAllTypes)) {
		DWORD index;
		for (index = 0; index < self->rule_count; ++index)
			self->rules[index].uncached = !on;
	}
	LeaveCriticalSection(&self->lock);
	if (!on)
		loader_clear(face, identity);
	return status;
}

static HRESULT WINAPI loader_enumerate(IDirectMusicLoader8 *face, REFGUID identity, DWORD index, DMUS_OBJECTDESC *out)
{
	loader *const self = of_loader(face);
	HRESULT status = S_FALSE;
	DWORD at;
	if (!identity || !out)
		return E_POINTER;
	EnterCriticalSection(&self->lock);
	for (at = 0; at < self->count; ++at) {
		const entry *const one = &self->entries[at];
		if ((!same(identity, &GUID_DirectMusicAllTypes) && !same(identity, &one->about.guidClass)) || index--)
			continue;
		at = out->dwSize ? min(out->dwSize, (DWORD)sizeof *out) : sizeof *out;
		memcpy(out, &one->about, at);
		out->dwSize = at;
		out->dwValidData &= ~(DMUS_OBJ_MEMORY | DMUS_OBJ_STREAM);
		if (one->object)
			out->dwValidData |= DMUS_OBJ_LOADED;
		status = S_OK;
		break;
	}
	LeaveCriticalSection(&self->lock);
	return status;
}

static void WINAPI loader_collect(IDirectMusicLoader8 *self) { (void)self; }

static HRESULT WINAPI loader_from_file(IDirectMusicLoader8 *self, REFGUID identity, REFIID iid, WCHAR *path, void **out)
{
	DMUS_OBJECTDESC wanted = {.dwSize = sizeof wanted, .dwValidData = DMUS_OBJ_CLASS | DMUS_OBJ_FILENAME};
	if (!identity || !path || !out)
		return E_POINTER;
	if (lstrlenW(path) >= DMUS_MAX_FILENAME)
		return DMUS_E_LOADER_BADPATH;
	wanted.guidClass = *identity;
	lstrcpyW(wanted.wszFileName, path);
	if (path[0] == '\\' || (path[0] && path[1] == ':'))
		wanted.dwValidData |= DMUS_OBJ_FULLPATH;
	return loader_get(self, &wanted, iid, out);
}

static IDirectMusicLoader8Vtbl loader_table = {IDENTITY(IDirectMusicLoader8), loader_get, loader_set, loader_folder, loader_scan, loader_cache,
	loader_release_object, loader_clear, loader_enable, loader_enumerate, loader_collect, loader_release_unknown, loader_from_file};

static void destroy_loader(thing *thing)
{
	loader *const self = (loader *)thing;
	while (self->count)
		drop_entry(&self->entries[--self->count]);
	LocalFree(self->entries);
	LocalFree(self->rules);
	DeleteCriticalSection(&self->lock);
}

static const IID *const loader_faces[] = {&IID_IDirectMusicLoader, &IID_IDirectMusicLoader8, NULL};
static const kind loader_kind = {.faces = loader_faces, .destroy = destroy_loader};

HRESULT new_loader(REFIID iid, void **out)
{
	loader *const made = new_thing(sizeof *made, &loader_kind, &loader_table);
	if (made)
		InitializeCriticalSection(&made->lock);
	return hand_out(made, iid, out);
}

/* ---- containers ---- */

typedef struct {
	IDirectMusicObject *object;
	WCHAR alias[DMUS_MAX_NAME];
} contained;

typedef struct {
	thing thing;
	contained *objects;
	DWORD count;
} container;

static HRESULT WINAPI container_enumerate(IDirectMusicContainer *face, REFGUID identity, DWORD index, DMUS_OBJECTDESC *out, WCHAR *alias)
{
	const container *const self = (container *)face;
	DWORD at;
	if (!identity)
		return E_POINTER;
	for (at = 0; at < self->count; ++at) {
		DMUS_OBJECTDESC about = {.dwSize = sizeof about};
		IDirectMusicObject_GetDescriptor(self->objects[at].object, &about);
		if ((!same(identity, &GUID_DirectMusicAllTypes) && !same(identity, &about.guidClass)) || index--)
			continue;
		if (out) {
			about.dwSize = out->dwSize ? min(out->dwSize, (DWORD)sizeof *out) : sizeof *out;
			memcpy(out, &about, about.dwSize);
		}
		if (alias)
			lstrcpynW(alias, self->objects[at].alias, DMUS_MAX_FILENAME);
		return self->objects[at].alias[0] || !alias ? S_OK : S_FALSE;
	}
	return S_FALSE;
}

static IDirectMusicContainerVtbl container_table = {IDENTITY(IDirectMusicContainer), container_enumerate};

static void empty_container(container *self)
{
	while (self->count) {
		IDirectMusicObject_Release(self->objects[self->count - 1].object);
		--self->count;
	}
	LocalFree(self->objects);
	self->objects = NULL;
}

static HRESULT load_contained(container *self, const chunk *whole, IDirectMusicLoader *loader)
{
	DMUS_IO_CONTAINED_OBJECT_HEADER header;
	contained *const place = &self->objects[self->count];
	IPersistStream *persist;
	IStream *stream;
	chunk part;
	DWORD at = 0;
	HRESULT status;
	if (!find_chunk(whole, DMUS_FOURCC_CONTAINED_OBJECT_CHUNK, 0, &part))
		return DMUS_E_INVALID_CONTAINER_OBJECT;
	read_struct(&part, &header, sizeof header);
	if (find_chunk(whole, DMUS_FOURCC_CONTAINED_ALIAS_CHUNK, 0, &part))
		read_text(&part, place->alias, DMUS_MAX_NAME);
	if (find_chunk(whole, FOURCC_LIST, DMUS_FOURCC_REF_LIST, &part))
		status = load_reference(&part, loader, &IID_IDirectMusicObject, (void **)&place->object);
	else {
		while (next_chunk(whole, &at, &part))
			if (header.ckid ? part.name == header.ckid && !part.type : part.type == header.fccType)
				break;
		if (header.ckid ? part.name != header.ckid : part.type != header.fccType)
			return DMUS_E_INVALID_CONTAINER_OBJECT;
		if (FAILED(status = new_object(&header.guidClassID, &place->object)))
			return status;
		if (SUCCEEDED(status = IDirectMusicObject_QueryInterface(place->object, &IID_IPersistStream, (void **)&persist))) {
			const DWORD ahead = part.type ? 12 : 8;
			if (SUCCEEDED(status = new_stream(part.data - ahead, part.size + ahead, loader, &stream))) {
				status = IPersistStream_Load(persist, stream);
				IStream_Release(stream);
			}
			IPersistStream_Release(persist);
		}
		if (FAILED(status)) {
			IDirectMusicObject_Release(place->object);
			return status;
		}
		/* The objects that come after this one find it with the loader. */
		if (loader)
			IDirectMusicLoader_CacheObject(loader, place->object);
	}
	if (SUCCEEDED(status))
		++self->count;
	return status;
}

static HRESULT load_container(thing *thing, const chunk *whole, IDirectMusicLoader *loader)
{
	container *const self = (container *)thing;
	chunk list, one;
	DWORD at = 0, room = 0;
	HRESULT result = S_OK;
	if (whole->type != DMUS_FOURCC_CONTAINER_FORM)
		return DMUS_E_DESCEND_CHUNK_FAIL;
	empty_container(self);
	if (!find_chunk(whole, FOURCC_LIST, DMUS_FOURCC_CONTAINED_OBJECTS_LIST, &list))
		return S_OK;
	while (next_chunk(&list, &at, &one))
		++room;
	if (!(self->objects = LocalAlloc(LPTR, (room + 1) * sizeof *self->objects)))
		return E_OUTOFMEMORY;
	for (at = 0; next_chunk(&list, &at, &one);)
		if (one.type == DMUS_FOURCC_CONTAINED_OBJECT_LIST && FAILED(load_contained(self, &one, loader)))
			result = DMUS_S_PARTIALLOAD;
	return result;
}

static void destroy_container(thing *self) { empty_container((container *)self); }

static const IID *const container_faces[] = {&IID_IDirectMusicContainer, NULL};
static const kind container_kind = {&CLSID_DirectMusicContainer, container_faces, load_container, destroy_container, NULL};

HRESULT new_container(REFIID iid, void **out) { return hand_out(new_thing(sizeof(container), &container_kind, &container_table), iid, out); }
