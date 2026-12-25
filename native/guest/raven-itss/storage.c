/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven itss component: the directories of a compiled help file as storages and its files as streams. Nothing in them can be changed. */
#include "chm.h"

typedef struct {
	IStorage face;
	LONG references;
	chm *file;
	/* With slashes at both ends. */
	WCHAR directory[1];
} storage;

typedef struct {
	IStream face;
	LONG references;
	chm *file;
	const entry *from;
	ULONGLONG at;
} stream;

typedef struct {
	IEnumSTATSTG face;
	LONG references;
	chm *file;
	int next;
	WCHAR directory[1];
} list;

static HRESULT refused(void) { return STG_E_ACCESSDENIED; }

static WCHAR *copy_name(const WCHAR *from, int length)
{
	WCHAR *const made = CoTaskMemAlloc((length + 1) * sizeof *made);
	if (made) {
		CopyMemory(made, from, length * sizeof *made);
		made[length] = 0;
	}
	return made;
}

/* The last part of a name, without the slash at the end of a directory. */
static void leaf_of(const WCHAR *name, const WCHAR **leaf, int *length)
{
	int end = lstrlenW(name), start;
	if (end > 1 && name[end - 1] == '/')
		--end;
	for (start = end; start && name[start - 1] != '/'; --start)
		;
	*leaf = name + start;
	*length = end - start;
}

/* ---- streams ---- */

static HRESULT WINAPI stream_QueryInterface(IStream *face, REFIID riid, void **out)
{
	if (!out)
		return E_POINTER;
	*out = NULL;
	if (!IsEqualGUID(riid, &IID_IUnknown) && !IsEqualGUID(riid, &IID_ISequentialStream) && !IsEqualGUID(riid, &IID_IStream))
		return E_NOINTERFACE;
	*out = face;
	IStream_AddRef(face);
	return S_OK;
}

static ULONG WINAPI stream_AddRef(IStream *face) { return InterlockedIncrement(&CONTAINING_RECORD(face, stream, face)->references); }

static ULONG WINAPI stream_Release(IStream *face)
{
	stream *const self = CONTAINING_RECORD(face, stream, face);
	const ULONG left = InterlockedDecrement(&self->references);
	if (!left) {
		chm_drop(self->file);
		release_memory(self);
		InterlockedDecrement(&objects);
	}
	return left;
}

static HRESULT WINAPI stream_Read(IStream *face, void *out, ULONG size, ULONG *got)
{
	stream *const self = CONTAINING_RECORD(face, stream, face);
	ULONG done = 0;
	const HRESULT status = out ? chm_read(self->file, self->from, self->at, out, size, &done) : STG_E_INVALIDPOINTER;
	self->at += done;
	if (got)
		*got = done;
	return FAILED(status) ? status : done == size ? S_OK : S_FALSE;
}

static HRESULT WINAPI stream_Write(IStream *face, const void *from, ULONG size, ULONG *done) { return refused(); }

static HRESULT WINAPI stream_Seek(IStream *face, LARGE_INTEGER by, DWORD from, ULARGE_INTEGER *at)
{
	stream *const self = CONTAINING_RECORD(face, stream, face);
	const LONGLONG base = from == STREAM_SEEK_SET ? 0 : from == STREAM_SEEK_CUR ? (LONGLONG)self->at : (LONGLONG)self->from->size;
	if (from > STREAM_SEEK_END || base + by.QuadPart < 0)
		return STG_E_INVALIDFUNCTION;
	self->at = base + by.QuadPart;
	if (at)
		at->QuadPart = self->at;
	return S_OK;
}

static HRESULT WINAPI stream_SetSize(IStream *face, ULARGE_INTEGER size) { return refused(); }

static HRESULT WINAPI stream_CopyTo(IStream *face, IStream *to, ULARGE_INTEGER size, ULARGE_INTEGER *got, ULARGE_INTEGER *put)
{
	BYTE piece[4096];
	ULONGLONG copied = 0;
	HRESULT status = S_OK;
	while (copied < size.QuadPart && SUCCEEDED(status)) {
		ULONG part = 0, written = 0;
		status = stream_Read(face, piece, (ULONG)min(sizeof piece, size.QuadPart - copied), &part);
		if (FAILED(status) || !part)
			break;
		status = IStream_Write(to, piece, part, &written);
		copied += part;
	}
	if (got)
		got->QuadPart = copied;
	if (put)
		put->QuadPart = copied;
	return FAILED(status) ? status : S_OK;
}

static HRESULT WINAPI stream_Commit(IStream *face, DWORD flags) { return S_OK; }

static HRESULT WINAPI stream_Revert(IStream *face) { return S_OK; }

static HRESULT WINAPI stream_LockRegion(IStream *face, ULARGE_INTEGER from, ULARGE_INTEGER size, DWORD kind) { return STG_E_INVALIDFUNCTION; }

static HRESULT WINAPI stream_UnlockRegion(IStream *face, ULARGE_INTEGER from, ULARGE_INTEGER size, DWORD kind) { return STG_E_INVALIDFUNCTION; }

static HRESULT describe(chm *file, const entry *from, BOOL directory, DWORD flags, STATSTG *out)
{
	ZeroMemory(out, sizeof *out);
	out->type = directory ? STGTY_STORAGE : STGTY_STREAM;
	out->cbSize.QuadPart = directory ? 0 : from->size;
	out->mtime = out->ctime = out->atime = *chm_time(file);
	out->grfMode = STGM_READ | STGM_SHARE_DENY_WRITE;
	if (!(flags & STATFLAG_NONAME)) {
		const WCHAR *leaf;
		int length;
		leaf_of(from->name, &leaf, &length);
		if (!(out->pwcsName = copy_name(leaf, length)))
			return STG_E_INSUFFICIENTMEMORY;
	}
	return S_OK;
}

static HRESULT WINAPI stream_Stat(IStream *face, STATSTG *out, DWORD flags)
{
	const stream *const self = CONTAINING_RECORD(face, stream, face);
	return out ? describe(self->file, self->from, FALSE, flags, out) : STG_E_INVALIDPOINTER;
}

static HRESULT WINAPI stream_Clone(IStream *face, IStream **out)
{
	const stream *const self = CONTAINING_RECORD(face, stream, face);
	const HRESULT status = stream_create(self->file, self->from, out);
	if (SUCCEEDED(status))
		CONTAINING_RECORD(*out, stream, face)->at = self->at;
	return status;
}

static IStreamVtbl stream_methods = {stream_QueryInterface, stream_AddRef, stream_Release, stream_Read, stream_Write, stream_Seek, stream_SetSize,
	stream_CopyTo, stream_Commit, stream_Revert, stream_LockRegion, stream_UnlockRegion, stream_Stat, stream_Clone};

HRESULT stream_create(chm *file, const entry *from, IStream **out)
{
	stream *const self = allocate(sizeof *self);
	*out = NULL;
	if (!self)
		return E_OUTOFMEMORY;
	self->face.lpVtbl = &stream_methods;
	self->references = 1;
	self->file = file;
	self->from = from;
	chm_add(file);
	InterlockedIncrement(&objects);
	*out = &self->face;
	return S_OK;
}

/* ---- what is in a directory ---- */

static HRESULT list_create(chm *file, const WCHAR *directory, int next, IEnumSTATSTG **out);

static HRESULT WINAPI list_QueryInterface(IEnumSTATSTG *face, REFIID riid, void **out)
{
	if (!out)
		return E_POINTER;
	*out = NULL;
	if (!IsEqualGUID(riid, &IID_IUnknown) && !IsEqualGUID(riid, &IID_IEnumSTATSTG))
		return E_NOINTERFACE;
	*out = face;
	IEnumSTATSTG_AddRef(face);
	return S_OK;
}

static ULONG WINAPI list_AddRef(IEnumSTATSTG *face) { return InterlockedIncrement(&CONTAINING_RECORD(face, list, face)->references); }

static ULONG WINAPI list_Release(IEnumSTATSTG *face)
{
	list *const self = CONTAINING_RECORD(face, list, face);
	const ULONG left = InterlockedDecrement(&self->references);
	if (!left) {
		chm_drop(self->file);
		release_memory(self);
		InterlockedDecrement(&objects);
	}
	return left;
}

/* The next entry right below the directory: a file, or a directory by its own entry. */
static const entry *next_child(list *self, BOOL *directory)
{
	const int length = lstrlenW(self->directory);
	const entry *one;
	while ((one = chm_entry(self->file, self->next)) && !StrCmpNIW(one->name, self->directory, length)) {
		const WCHAR *const rest = one->name + length, *slash = StrChrW(rest, '/');
		++self->next;
		if (!*rest || (slash && slash[1]))
			continue;
		*directory = slash != NULL;
		return one;
	}
	return NULL;
}

static HRESULT WINAPI list_Next(IEnumSTATSTG *face, ULONG count, STATSTG *out, ULONG *got)
{
	list *const self = CONTAINING_RECORD(face, list, face);
	ULONG done = 0;
	const entry *one;
	BOOL directory;
	HRESULT status = S_OK;
	while (done < count && SUCCEEDED(status) && (one = next_child(self, &directory)))
		if (SUCCEEDED(status = describe(self->file, one, directory, 0, out + done)))
			++done;
	if (got)
		*got = done;
	return FAILED(status) ? status : done == count ? S_OK : S_FALSE;
}

static HRESULT WINAPI list_Skip(IEnumSTATSTG *face, ULONG count)
{
	list *const self = CONTAINING_RECORD(face, list, face);
	BOOL directory;
	while (count && next_child(self, &directory))
		--count;
	return count ? S_FALSE : S_OK;
}

static HRESULT WINAPI list_Reset(IEnumSTATSTG *face)
{
	list *const self = CONTAINING_RECORD(face, list, face);
	self->next = chm_first(self->file, self->directory);
	return S_OK;
}

static HRESULT WINAPI list_Clone(IEnumSTATSTG *face, IEnumSTATSTG **out)
{
	const list *const self = CONTAINING_RECORD(face, list, face);
	return list_create(self->file, self->directory, self->next, out);
}

static IEnumSTATSTGVtbl list_methods = {list_QueryInterface, list_AddRef, list_Release, list_Next, list_Skip, list_Reset, list_Clone};

static HRESULT list_create(chm *file, const WCHAR *directory, int next, IEnumSTATSTG **out)
{
	list *const self = allocate(sizeof *self + lstrlenW(directory) * sizeof(WCHAR));
	*out = NULL;
	if (!self)
		return E_OUTOFMEMORY;
	self->face.lpVtbl = &list_methods;
	self->references = 1;
	self->file = file;
	self->next = next;
	lstrcpyW(self->directory, directory);
	chm_add(file);
	InterlockedIncrement(&objects);
	*out = &self->face;
	return S_OK;
}

/* ---- directories ---- */

static HRESULT WINAPI storage_QueryInterface(IStorage *face, REFIID riid, void **out)
{
	if (!out)
		return E_POINTER;
	*out = NULL;
	if (!IsEqualGUID(riid, &IID_IUnknown) && !IsEqualGUID(riid, &IID_IStorage))
		return E_NOINTERFACE;
	*out = face;
	IStorage_AddRef(face);
	return S_OK;
}

static ULONG WINAPI storage_AddRef(IStorage *face) { return InterlockedIncrement(&CONTAINING_RECORD(face, storage, face)->references); }

static ULONG WINAPI storage_Release(IStorage *face)
{
	storage *const self = CONTAINING_RECORD(face, storage, face);
	const ULONG left = InterlockedDecrement(&self->references);
	if (!left) {
		chm_drop(self->file);
		release_memory(self);
		InterlockedDecrement(&objects);
	}
	return left;
}

/* The whole name of a file or, with a slash at its end, of a directory. */
static WCHAR *whole_name(const storage *self, const OLECHAR *name, BOOL directory)
{
	WCHAR *const made = allocate((lstrlenW(self->directory) + lstrlenW(name) + 2) * sizeof(WCHAR)), *at;
	if (!made)
		return NULL;
	lstrcpyW(made, self->directory);
	lstrcatW(made, *name == '/' || *name == '\\' ? name + 1 : name);
	for (at = made; *at; ++at)
		if (*at == '\\')
			*at = '/';
	if (directory && at[-1] != '/')
		lstrcatW(made, L"/");
	return made;
}

static HRESULT WINAPI storage_CreateStream(IStorage *face, const OLECHAR *name, DWORD mode, DWORD first, DWORD second, IStream **out) { return refused(); }

static HRESULT WINAPI storage_OpenStream(IStorage *face, const OLECHAR *name, void *first, DWORD mode, DWORD second, IStream **out)
{
	const storage *const self = CONTAINING_RECORD(face, storage, face);
	WCHAR *whole;
	const entry *found;
	if (!out || !name)
		return STG_E_INVALIDPOINTER;
	*out = NULL;
	if (!(whole = whole_name(self, name, FALSE)))
		return E_OUTOFMEMORY;
	/* The files that describe the compiled one, which start with two colons, stand beside its root. */
	found = chm_find(self->file, whole[0] == '/' && whole[1] == ':' ? whole + 1 : whole);
	release_memory(whole);
	return found ? stream_create(self->file, found, out) : STG_E_FILENOTFOUND;
}

static HRESULT WINAPI storage_CreateStorage(IStorage *face, const OLECHAR *name, DWORD mode, DWORD first, DWORD second, IStorage **out) { return refused(); }

static HRESULT WINAPI storage_OpenStorage(IStorage *face, const OLECHAR *name, IStorage *priority, DWORD mode, SNB exclude, DWORD reserved, IStorage **out)
{
	const storage *const self = CONTAINING_RECORD(face, storage, face);
	const entry *found;
	WCHAR *whole;
	HRESULT status = STG_E_FILENOTFOUND;
	if (!out || !name)
		return STG_E_INVALIDPOINTER;
	*out = NULL;
	if (!(whole = whole_name(self, name, TRUE)))
		return E_OUTOFMEMORY;
	if ((found = chm_entry(self->file, chm_first(self->file, whole))) && !StrCmpNIW(found->name, whole, lstrlenW(whole)))
		status = storage_create(self->file, whole, out);
	release_memory(whole);
	return status;
}

static HRESULT WINAPI storage_CopyTo(IStorage *face, DWORD count, const IID *exclude, SNB names, IStorage *to)
{
	IEnumSTATSTG *all;
	STATSTG one;
	HRESULT status = IStorage_EnumElements(face, 0, NULL, 0, &all);
	if (FAILED(status))
		return status;
	while (SUCCEEDED(status) && IEnumSTATSTG_Next(all, 1, &one, NULL) == S_OK) {
		static const ULARGE_INTEGER whole = {.QuadPart = ~0ull};
		if (one.type == STGTY_STREAM) {
			IStream *from = NULL, *into = NULL;
			if (SUCCEEDED(status = storage_OpenStream(face, one.pwcsName, NULL, STGM_READ, 0, &from)) &&
				SUCCEEDED(status = IStorage_CreateStream(to, one.pwcsName, STGM_CREATE | STGM_WRITE | STGM_SHARE_EXCLUSIVE, 0, 0, &into)))
				status = IStream_CopyTo(from, into, whole, NULL, NULL);
			if (from)
				IStream_Release(from);
			if (into)
				IStream_Release(into);
		} else {
			IStorage *from = NULL, *into = NULL;
			if (SUCCEEDED(status = storage_OpenStorage(face, one.pwcsName, NULL, STGM_READ, NULL, 0, &from)) &&
				SUCCEEDED(status = IStorage_CreateStorage(to, one.pwcsName, STGM_CREATE | STGM_WRITE | STGM_SHARE_EXCLUSIVE, 0, 0, &into)))
				status = IStorage_CopyTo(from, 0, NULL, NULL, into);
			if (from)
				IStorage_Release(from);
			if (into)
				IStorage_Release(into);
		}
		CoTaskMemFree(one.pwcsName);
	}
	IEnumSTATSTG_Release(all);
	return status;
}

static HRESULT WINAPI storage_MoveElementTo(IStorage *face, const OLECHAR *name, IStorage *to, const OLECHAR *as, DWORD flags) { return refused(); }

static HRESULT WINAPI storage_Commit(IStorage *face, DWORD flags) { return S_OK; }

static HRESULT WINAPI storage_Revert(IStorage *face) { return S_OK; }

static HRESULT WINAPI storage_EnumElements(IStorage *face, DWORD first, void *second, DWORD third, IEnumSTATSTG **out)
{
	const storage *const self = CONTAINING_RECORD(face, storage, face);
	return out ? list_create(self->file, self->directory, chm_first(self->file, self->directory), out) : STG_E_INVALIDPOINTER;
}

static HRESULT WINAPI storage_DestroyElement(IStorage *face, const OLECHAR *name) { return refused(); }

static HRESULT WINAPI storage_RenameElement(IStorage *face, const OLECHAR *name, const OLECHAR *as) { return refused(); }

static HRESULT WINAPI storage_SetElementTimes(IStorage *face, const OLECHAR *name, const FILETIME *created, const FILETIME *read, const FILETIME *written)
{
	return refused();
}

static HRESULT WINAPI storage_SetClass(IStorage *face, REFCLSID id) { return refused(); }

static HRESULT WINAPI storage_SetStateBits(IStorage *face, DWORD bits, DWORD which) { return refused(); }

static HRESULT WINAPI storage_Stat(IStorage *face, STATSTG *out, DWORD flags)
{
	const storage *const self = CONTAINING_RECORD(face, storage, face);
	const entry own = {(WCHAR *)self->directory};
	return out ? describe(self->file, &own, TRUE, flags, out) : STG_E_INVALIDPOINTER;
}

static IStorageVtbl storage_methods = {storage_QueryInterface, storage_AddRef, storage_Release, storage_CreateStream, storage_OpenStream,
	storage_CreateStorage, storage_OpenStorage, storage_CopyTo, storage_MoveElementTo, storage_Commit, storage_Revert, storage_EnumElements,
	storage_DestroyElement, storage_RenameElement, storage_SetElementTimes, storage_SetClass, storage_SetStateBits, storage_Stat};

HRESULT storage_create(chm *file, const WCHAR *directory, IStorage **out)
{
	storage *const self = allocate(sizeof *self + lstrlenW(directory) * sizeof(WCHAR));
	*out = NULL;
	if (!self)
		return E_OUTOFMEMORY;
	self->face.lpVtbl = &storage_methods;
	self->references = 1;
	self->file = file;
	lstrcpyW(self->directory, directory);
	chm_add(file);
	InterlockedIncrement(&objects);
	*out = &self->face;
	return S_OK;
}
