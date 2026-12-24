/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven dmime component: what all the objects have in common, and how they are read from files. */
#include "music.h"

/* ---- identity ---- */

HRESULT WINAPI thing_query(thing *self, REFIID iid, void **out)
{
	const IID *const *face;
	void *found = NULL;
	if (!out)
		return E_POINTER;
	if (same(iid, &IID_IUnknown))
		found = self;
	for (face = self->kind->faces; !found && *face; ++face)
		if (same(iid, *face))
			found = self;
	if (!found && self->kind->load) {
		if (same(iid, &IID_IDirectMusicObject))
			found = &self->object;
		else if (same(iid, &IID_IPersistStream) || same(iid, &IID_IPersist))
			found = &self->persist;
	}
	if (!found && self->kind->other)
		found = self->kind->other(self, iid);
	*out = found;
	if (!found)
		return E_NOINTERFACE;
	thing_reference(self);
	return S_OK;
}

ULONG WINAPI thing_reference(thing *self) { return InterlockedIncrement(&self->references); }

ULONG WINAPI thing_release(thing *self)
{
	const ULONG left = InterlockedDecrement(&self->references);
	if (!left) {
		if (self->kind->destroy)
			self->kind->destroy(self);
		LocalFree(self);
	}
	return left;
}

void *known(void *face, const kind *kind)
{
	/* An object of the program has another identity method in the same place. */
	if (!face || ((IUnknown *)face)->lpVtbl->QueryInterface != (HRESULT (WINAPI *)(IUnknown *, REFIID, void **))thing_query)
		return NULL;
	return ((thing *)face)->kind == kind ? face : NULL;
}

HRESULT hand_out(void *made, REFIID iid, void **out)
{
	HRESULT status;
	if (!made)
		return E_OUTOFMEMORY;
	status = thing_query(made, iid, out);
	thing_release(made);
	return status;
}

/* ---- IDirectMusicObject ---- */

static thing *of_object(IDirectMusicObject *self) { return CONTAINING_RECORD(self, thing, object); }
static HRESULT WINAPI object_query(IDirectMusicObject *self, REFIID iid, void **out) { return thing_query(of_object(self), iid, out); }
static ULONG WINAPI object_reference(IDirectMusicObject *self) { return thing_reference(of_object(self)); }
static ULONG WINAPI object_release(IDirectMusicObject *self) { return thing_release(of_object(self)); }

static HRESULT WINAPI object_describe(IDirectMusicObject *self, DMUS_OBJECTDESC *out)
{
	if (!out)
		return E_POINTER;
	*out = of_object(self)->about;
	out->dwSize = sizeof *out;
	return S_OK;
}

static HRESULT WINAPI object_set(IDirectMusicObject *self, DMUS_OBJECTDESC *given)
{
	DMUS_OBJECTDESC *const about = &of_object(self)->about;
	const DWORD known_parts = DMUS_OBJ_OBJECT | DMUS_OBJ_CLASS | DMUS_OBJ_NAME | DMUS_OBJ_CATEGORY | DMUS_OBJ_FILENAME | DMUS_OBJ_FULLPATH | DMUS_OBJ_URL |
		DMUS_OBJ_VERSION | DMUS_OBJ_DATE;
	if (!given)
		return E_POINTER;
	if (given->dwValidData & DMUS_OBJ_OBJECT)
		about->guidObject = given->guidObject;
	if (given->dwValidData & DMUS_OBJ_NAME)
		memcpy(about->wszName, given->wszName, sizeof about->wszName);
	if (given->dwValidData & DMUS_OBJ_CATEGORY)
		memcpy(about->wszCategory, given->wszCategory, sizeof about->wszCategory);
	if (given->dwValidData & (DMUS_OBJ_FILENAME | DMUS_OBJ_FULLPATH | DMUS_OBJ_URL))
		memcpy(about->wszFileName, given->wszFileName, sizeof about->wszFileName);
	if (given->dwValidData & DMUS_OBJ_VERSION)
		about->vVersion = given->vVersion;
	if (given->dwValidData & DMUS_OBJ_DATE)
		about->ftDate = given->ftDate;
	about->dwValidData |= given->dwValidData & known_parts;
	/* The class is the object's own, whatever the caller says. */
	if (!(given->dwValidData & ~known_parts))
		return S_OK;
	given->dwValidData &= known_parts;
	return S_FALSE;
}

/* The bytes of the chunk a stream stands at. The stream ends up behind it. */
static BYTE *read_whole(IStream *stream, chunk *out)
{
	DWORD header[2], done = 0, left, read;
	BYTE *bytes;
	if (FAILED(IStream_Read(stream, header, sizeof header, &read)) || read != sizeof header)
		return NULL;
	if (header[0] == mmioFOURCC('M', 'T', 'h', 'd')) {
		/* A MIDI file is no RIFF file: it goes on to the end of the stream. */
		STATSTG stat;
		LARGE_INTEGER none = {.QuadPart = 0};
		ULARGE_INTEGER here;
		if (FAILED(IStream_Stat(stream, &stat, STATFLAG_NONAME)) || FAILED(IStream_Seek(stream, none, STREAM_SEEK_CUR, &here)) ||
			stat.cbSize.QuadPart < here.QuadPart || stat.cbSize.QuadPart - here.QuadPart > 0x7ffffff0)
			return NULL;
		left = (DWORD)(stat.cbSize.QuadPart - here.QuadPart);
	} else if ((left = header[1]) > 0x7ffffff0) {
		return NULL;
	}
	if (!(bytes = LocalAlloc(LMEM_FIXED, left + sizeof header + 1)))
		return NULL;
	memcpy(bytes, header, sizeof header);
	while (done < left && SUCCEEDED(IStream_Read(stream, bytes + sizeof header + done, left - done, &read)) && read)
		done += read;
	if (header[0] == mmioFOURCC('M', 'T', 'h', 'd')) {
		out->name = header[0];
		out->type = 0;
		out->data = bytes;
		out->size = done + sizeof header;
		return bytes;
	}
	/* What is missing of a file that was cut is just not there. */
	((DWORD *)bytes)[1] = done;
	if (first_chunk(bytes, done + sizeof header, out))
		return bytes;
	LocalFree(bytes);
	return NULL;
}

static HRESULT WINAPI object_parse(IDirectMusicObject *self, IStream *stream, DMUS_OBJECTDESC *out)
{
	chunk whole;
	BYTE *bytes;
	if (!stream || !out)
		return E_POINTER;
	if (!(bytes = read_whole(stream, &whole)))
		return DMUS_E_CHUNKNOTFOUND;
	out->dwValidData = DMUS_OBJ_CLASS;
	out->guidClass = *of_object(self)->kind->identity;
	read_about(&whole, out);
	LocalFree(bytes);
	return S_OK;
}

static IDirectMusicObjectVtbl object_table = {object_query, object_reference, object_release, object_describe, object_set, object_parse};

/* ---- IPersistStream ---- */

static thing *of_persist(IPersistStream *self) { return CONTAINING_RECORD(self, thing, persist); }
static HRESULT WINAPI persist_query(IPersistStream *self, REFIID iid, void **out) { return thing_query(of_persist(self), iid, out); }
static ULONG WINAPI persist_reference(IPersistStream *self) { return thing_reference(of_persist(self)); }
static ULONG WINAPI persist_release(IPersistStream *self) { return thing_release(of_persist(self)); }

static HRESULT WINAPI persist_class(IPersistStream *self, CLSID *out)
{
	return out ? (*out = *of_persist(self)->kind->identity, S_OK) : E_POINTER;
}

static HRESULT WINAPI persist_dirty(IPersistStream *self)
{
	(void)self;
	return S_FALSE;
}

static HRESULT WINAPI persist_load(IPersistStream *self, IStream *stream)
{
	thing *const mine = of_persist(self);
	IDirectMusicLoader *loader = NULL;
	IDirectMusicGetLoader *knows;
	DMUS_OBJECTDESC found = {0};
	chunk whole;
	BYTE *bytes;
	HRESULT status;
	if (!stream)
		return E_POINTER;
	if (!(bytes = read_whole(stream, &whole)))
		return DMUS_E_UNSUPPORTED_STREAM;
	if (SUCCEEDED(IStream_QueryInterface(stream, &IID_IDirectMusicGetLoader, (void **)&knows))) {
		IDirectMusicGetLoader_GetLoader(knows, &loader);
		IDirectMusicGetLoader_Release(knows);
	}
	read_about(&whole, &found);
	object_set(&mine->object, &found);
	status = mine->kind->load(mine, &whole, loader);
	if (SUCCEEDED(status))
		mine->about.dwValidData |= DMUS_OBJ_LOADED;
	if (loader)
		IDirectMusicLoader_Release(loader);
	LocalFree(bytes);
	return status;
}

static HRESULT WINAPI persist_save(IPersistStream *self, IStream *stream, BOOL clear)
{
	(void)self, (void)stream, (void)clear;
	return E_NOTIMPL;
}

static HRESULT WINAPI persist_size(IPersistStream *self, ULARGE_INTEGER *out)
{
	(void)self, (void)out;
	return E_NOTIMPL;
}

static IPersistStreamVtbl persist_table = {persist_query, persist_reference, persist_release, persist_class, persist_dirty, persist_load, persist_save,
	persist_size};

void *new_thing(SIZE_T size, const kind *kind, const void *table)
{
	thing *const made = LocalAlloc(LPTR, size);
	if (!made)
		return NULL;
	made->table = table;
	made->object.lpVtbl = &object_table;
	made->persist.lpVtbl = &persist_table;
	made->references = 1;
	made->kind = kind;
	made->about.dwSize = sizeof made->about;
	if (kind->identity) {
		made->about.dwValidData = DMUS_OBJ_CLASS;
		made->about.guidClass = *kind->identity;
	}
	return made;
}

/* ---- chunks ---- */

static BOOL lists(FOURCC name) { return name == FOURCC_RIFF || name == FOURCC_LIST; }

BOOL first_chunk(const BYTE *data, DWORD size, chunk *out)
{
	DWORD length;
	if (size < 8)
		return FALSE;
	memcpy(&out->name, data, 4);
	memcpy(&length, data + 4, 4);
	/* A chunk that goes past the end is cut there. */
	length = min(length, size - 8);
	out->type = 0;
	out->data = data + 8;
	out->size = length;
	if (lists(out->name)) {
		if (length < 4)
			return FALSE;
		memcpy(&out->type, data + 8, 4);
		out->data += 4;
		out->size -= 4;
	}
	return TRUE;
}

BOOL next_chunk(const chunk *parent, DWORD *at, chunk *out)
{
	const BYTE *end;
	if (*at >= parent->size || !first_chunk(parent->data + *at, parent->size - *at, out))
		return FALSE;
	end = out->data + out->size;
	*at = (DWORD)(end - parent->data);
	*at += *at & 1;
	return TRUE;
}

BOOL find_chunk(const chunk *parent, FOURCC name, FOURCC type, chunk *out)
{
	DWORD at = 0;
	while (next_chunk(parent, &at, out))
		if (out->name == name && (!type || out->type == type))
			return TRUE;
	return FALSE;
}

void read_struct(const chunk *from, void *out, DWORD size)
{
	memset(out, 0, size);
	memcpy(out, from->data, min(size, from->size));
}

DWORD items_of(const chunk *from, DWORD *step, const BYTE **items)
{
	if (from->size < 4)
		return 0;
	memcpy(step, from->data, 4);
	*items = from->data + 4;
	return *step ? (from->size - 4) / *step : 0;
}

void read_text(const chunk *from, WCHAR *out, DWORD size)
{
	const DWORD length = min(from->size / sizeof(WCHAR), size - 1);
	memcpy(out, from->data, length * sizeof(WCHAR));
	out[length] = 0;
}

void read_about(const chunk *whole, DMUS_OBJECTDESC *about)
{
	chunk part, info;
	DWORD at = 0;
	if (!lists(whole->name))
		return;
	while (next_chunk(whole, &at, &part)) {
		if ((part.name == DMUS_FOURCC_GUID_CHUNK || part.name == mmioFOURCC('d', 'l', 'i', 'd')) && part.size >= sizeof(GUID)) {
			memcpy(&about->guidObject, part.data, sizeof(GUID));
			about->dwValidData |= DMUS_OBJ_OBJECT;
		} else if (part.name == DMUS_FOURCC_VERSION_CHUNK && part.size >= sizeof(DMUS_VERSION)) {
			memcpy(&about->vVersion, part.data, sizeof(DMUS_VERSION));
			about->dwValidData |= DMUS_OBJ_VERSION;
		} else if (part.name == DMUS_FOURCC_CATEGORY_CHUNK) {
			read_text(&part, about->wszCategory, DMUS_MAX_CATEGORY);
			about->dwValidData |= DMUS_OBJ_CATEGORY;
		} else if (part.name == FOURCC_LIST && part.type == DMUS_FOURCC_UNFO_LIST && find_chunk(&part, DMUS_FOURCC_UNAM_CHUNK, 0, &info)) {
			read_text(&info, about->wszName, DMUS_MAX_NAME);
			about->dwValidData |= DMUS_OBJ_NAME;
		} else if (part.name == FOURCC_LIST && part.type == mmioFOURCC('I', 'N', 'F', 'O') && find_chunk(&part, mmioFOURCC('I', 'N', 'A', 'M'), 0, &info)) {
			/* DLS collections and waves have their name as ANSI text. */
			const int length = MultiByteToWideChar(CP_ACP, 0, (const char *)info.data, (int)info.size, about->wszName, DMUS_MAX_NAME - 1);
			about->wszName[length] = 0;
			about->dwValidData |= DMUS_OBJ_NAME;
		}
	}
}

/* ---- streams over bytes ---- */

typedef struct {
	IStream stream;
	IDirectMusicGetLoader knows;
	LONG references;
	IDirectMusicLoader *loader;
	DWORD size, at;
	BYTE data[];
} bytes;

static bytes *of_stream(IStream *self) { return CONTAINING_RECORD(self, bytes, stream); }
static bytes *of_knows(IDirectMusicGetLoader *self) { return CONTAINING_RECORD(self, bytes, knows); }

static HRESULT query_bytes(bytes *self, REFIID iid, void **out)
{
	if (!out)
		return E_POINTER;
	*out = same(iid, &IID_IUnknown) || same(iid, &IID_ISequentialStream) || same(iid, &IID_IStream) ? (void *)&self->stream :
		same(iid, &IID_IDirectMusicGetLoader) && self->loader ? (void *)&self->knows : NULL;
	if (!*out)
		return E_NOINTERFACE;
	InterlockedIncrement(&self->references);
	return S_OK;
}

static ULONG release_bytes(bytes *self)
{
	const ULONG left = InterlockedDecrement(&self->references);
	if (!left) {
		if (self->loader)
			IDirectMusicLoader_Release(self->loader);
		LocalFree(self);
	}
	return left;
}

static HRESULT WINAPI stream_query(IStream *self, REFIID iid, void **out) { return query_bytes(of_stream(self), iid, out); }
static ULONG WINAPI stream_reference(IStream *self) { return InterlockedIncrement(&of_stream(self)->references); }
static ULONG WINAPI stream_release(IStream *self) { return release_bytes(of_stream(self)); }

static HRESULT WINAPI stream_read(IStream *self, void *out, ULONG size, ULONG *read)
{
	bytes *const mine = of_stream(self);
	const DWORD taken = min(size, mine->size - mine->at);
	memcpy(out, mine->data + mine->at, taken);
	mine->at += taken;
	if (read)
		*read = taken;
	return taken == size ? S_OK : S_FALSE;
}

static HRESULT WINAPI stream_write(IStream *self, const void *data, ULONG size, ULONG *written)
{
	(void)self, (void)data, (void)size, (void)written;
	return STG_E_ACCESSDENIED;
}

static HRESULT WINAPI stream_seek(IStream *self, LARGE_INTEGER move, DWORD origin, ULARGE_INTEGER *out)
{
	bytes *const mine = of_stream(self);
	const LONGLONG place = move.QuadPart + (origin == STREAM_SEEK_CUR ? mine->at : origin == STREAM_SEEK_END ? mine->size : 0);
	if (origin > STREAM_SEEK_END || place < 0)
		return STG_E_INVALIDFUNCTION;
	mine->at = (DWORD)min(place, (LONGLONG)mine->size);
	if (out)
		out->QuadPart = mine->at;
	return S_OK;
}

static HRESULT WINAPI stream_resize(IStream *self, ULARGE_INTEGER size)
{
	(void)self, (void)size;
	return STG_E_ACCESSDENIED;
}

static HRESULT WINAPI stream_copy(IStream *self, IStream *to, ULARGE_INTEGER size, ULARGE_INTEGER *read, ULARGE_INTEGER *written)
{
	bytes *const mine = of_stream(self);
	const DWORD taken = (DWORD)min(size.QuadPart, (ULONGLONG)(mine->size - mine->at));
	ULONG done = 0;
	const HRESULT status = to ? IStream_Write(to, mine->data + mine->at, taken, &done) : STG_E_INVALIDPOINTER;
	mine->at += taken;
	if (read)
		read->QuadPart = taken;
	if (written)
		written->QuadPart = done;
	return status;
}

static HRESULT WINAPI stream_commit(IStream *self, DWORD flags)
{
	(void)self, (void)flags;
	return S_OK;
}

static HRESULT WINAPI stream_revert(IStream *self)
{
	(void)self;
	return S_OK;
}

static HRESULT WINAPI stream_lock(IStream *self, ULARGE_INTEGER from, ULARGE_INTEGER size, DWORD type)
{
	(void)self, (void)from, (void)size, (void)type;
	return STG_E_INVALIDFUNCTION;
}

static HRESULT WINAPI stream_stat(IStream *self, STATSTG *out, DWORD flags)
{
	(void)flags;
	if (!out)
		return STG_E_INVALIDPOINTER;
	memset(out, 0, sizeof *out);
	out->type = STGTY_STREAM;
	out->cbSize.QuadPart = of_stream(self)->size;
	return S_OK;
}

static HRESULT WINAPI stream_clone(IStream *self, IStream **out)
{
	const bytes *const mine = of_stream(self);
	HRESULT status;
	if (!out)
		return STG_E_INVALIDPOINTER;
	if (SUCCEEDED(status = new_stream(mine->data, mine->size, mine->loader, out)))
		of_stream(*out)->at = mine->at;
	return status;
}

static IStreamVtbl stream_table = {stream_query, stream_reference, stream_release, stream_read, stream_write, stream_seek, stream_resize, stream_copy,
	stream_commit, stream_revert, stream_lock, stream_lock, stream_stat, stream_clone};

static HRESULT WINAPI knows_query(IDirectMusicGetLoader *self, REFIID iid, void **out) { return query_bytes(of_knows(self), iid, out); }
static ULONG WINAPI knows_reference(IDirectMusicGetLoader *self) { return InterlockedIncrement(&of_knows(self)->references); }
static ULONG WINAPI knows_release(IDirectMusicGetLoader *self) { return release_bytes(of_knows(self)); }

static HRESULT WINAPI knows_loader(IDirectMusicGetLoader *self, IDirectMusicLoader **out)
{
	if (!out)
		return E_POINTER;
	*out = of_knows(self)->loader;
	IDirectMusicLoader_AddRef(*out);
	return S_OK;
}

static IDirectMusicGetLoaderVtbl knows_table = {knows_query, knows_reference, knows_release, knows_loader};

HRESULT new_stream(const BYTE *data, DWORD size, IDirectMusicLoader *loader, IStream **out)
{
	bytes *const made = LocalAlloc(LMEM_FIXED, sizeof *made + size);
	if (!(*out = made ? &made->stream : NULL))
		return E_OUTOFMEMORY;
	made->stream.lpVtbl = &stream_table;
	made->knows.lpVtbl = &knows_table;
	made->references = 1;
	if ((made->loader = loader))
		IDirectMusicLoader_AddRef(loader);
	made->size = size;
	made->at = 0;
	memcpy(made->data, data, size);
	return S_OK;
}

/* ---- references ---- */

HRESULT load_reference(const chunk *list, IDirectMusicLoader *loader, REFIID iid, void **out)
{
	DMUS_OBJECTDESC wanted = {.dwSize = sizeof wanted};
	DMUS_IO_REFERENCE header;
	chunk part;
	*out = NULL;
	if (!loader)
		return DMUS_E_LOADER_FAILEDOPEN;
	if (!find_chunk(list, DMUS_FOURCC_REF_CHUNK, 0, &part))
		return DMUS_E_CHUNKNOTFOUND;
	read_struct(&part, &header, sizeof header);
	wanted.guidClass = header.guidClassID;
	wanted.dwValidData = DMUS_OBJ_CLASS;
	if (find_chunk(list, DMUS_FOURCC_GUID_CHUNK, 0, &part) && part.size >= sizeof(GUID)) {
		memcpy(&wanted.guidObject, part.data, sizeof(GUID));
		wanted.dwValidData |= DMUS_OBJ_OBJECT;
	}
	if (find_chunk(list, DMUS_FOURCC_NAME_CHUNK, 0, &part)) {
		read_text(&part, wanted.wszName, DMUS_MAX_NAME);
		wanted.dwValidData |= DMUS_OBJ_NAME;
	}
	if (find_chunk(list, DMUS_FOURCC_FILE_CHUNK, 0, &part)) {
		read_text(&part, wanted.wszFileName, DMUS_MAX_FILENAME);
		wanted.dwValidData |= DMUS_OBJ_FILENAME;
	}
	return IDirectMusicLoader_GetObject(loader, &wanted, iid, out);
}
