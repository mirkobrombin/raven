/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven hhctrl component: a compiled help file, what it says of itself and the windows it defines. */
#include "hhctrl.h"

typedef struct archive archive;
struct archive {
	const struct {
		HRESULT (WINAPI *QueryInterface)(archive *self, REFIID riid, void **out);
		ULONG (WINAPI *AddRef)(archive *self);
		ULONG (WINAPI *Release)(archive *self);
		void *StgCreateDocfile, *StgCreateDocfileOnILockBytes, *StgIsStorageFile, *StgIsStorageILockBytes;
		HRESULT (WINAPI *StgOpenStorage)(archive *self, const WCHAR *name, IStorage *first, DWORD mode, SNB exclude, DWORD reserved, IStorage **out);
	} *methods;
};

static const GUID archive_class = {0x5d02926a, 0x212e, 0x11d0, {0x9d, 0xf9, 0x00, 0xa0, 0xc9, 0x22, 0xe6, 0xec}};
static const GUID archive_face = {0x88cc31de, 0x27ab, 0x11d0, {0x9d, 0xf9, 0x00, 0xa0, 0xc9, 0x22, 0xe6, 0xec}};

static window_type *types;

/* ---- finding the file ---- */

static BOOL is_file(const WCHAR *path)
{
	const DWORD attributes = GetFileAttributesW(path);
	return attributes != INVALID_FILE_ATTRIBUTES && !(attributes & FILE_ATTRIBUTE_DIRECTORY);
}

static WCHAR *find_file(const WCHAR *name)
{
	static const WCHAR key[] = L"Software\\Microsoft\\Windows\\HTML Help";
	WCHAR path[MAX_PATH], folder[MAX_PATH];
	const WCHAR *const plain = PathFindFileNameW(name);
	DWORD size = sizeof folder;
	if (GetFullPathNameW(name, MAX_PATH, path, NULL) < MAX_PATH && is_file(path))
		return copy_text(path);
	/* Beside the program, where its installer said, and with the help of Windows. */
	if (GetModuleFileNameW(NULL, folder, MAX_PATH) && PathRemoveFileSpecW(folder) && PathCombineW(path, folder, name) && is_file(path))
		return copy_text(path);
	if (!RegGetValueW(HKEY_LOCAL_MACHINE, key, plain, RRF_RT_REG_SZ, NULL, folder, &size)) {
		if (PathCombineW(path, folder, plain) && is_file(path))
			return copy_text(path);
		if (is_file(folder))
			return copy_text(folder);
	}
	GetWindowsDirectoryW(folder, MAX_PATH);
	if (PathAppendW(folder, L"Help") && PathCombineW(path, folder, plain) && is_file(path))
		return copy_text(path);
	return NULL;
}

void split_name(const WCHAR *name, WCHAR **file, WCHAR **topic, WCHAR **window)
{
	const WCHAR *end, *parts;
	*file = *topic = *window = NULL;
	if (!name)
		return;
	if (!StrCmpNIW(name, L"ms-its:", 7))
		name += 7;
	else if (!StrCmpNIW(name, L"its:", 4))
		name += 4;
	else if (!StrCmpNIW(name, L"mk:@MSITStore:", 14))
		name += 14;
	end = StrChrW(name, '>');
	if (end && end[1])
		*window = copy_text(end + 1);
	if (!end)
		end = name + lstrlenW(name);
	parts = StrStrW(name, L"::");
	if (parts && parts < end) {
		if (parts + 2 < end)
			*topic = copy_part(parts + 2, end - parts - 2);
		end = parts;
	}
	if (end > name)
		*file = copy_part(name, end - name);
}

/* ---- reading it ---- */

char *read_part(const book *one, const WCHAR *name, DWORD *size)
{
	WCHAR *const own = copy_text(name + (*name == '/' || *name == '\\')), *at = own;
	IStorage *folder = one->storage;
	IStream *stream = NULL;
	STATSTG about;
	char *made = NULL;
	ULONG got = 0;
	if (size)
		*size = 0;
	if (!own)
		return NULL;
	IStorage_AddRef(folder);
	while (folder) {
		WCHAR *const slash = at + StrCSpnW(at, L"/\\");
		IStorage *next = NULL;
		if (!*slash)
			break;
		*slash = 0;
		if (FAILED(IStorage_OpenStorage(folder, at, NULL, STGM_READ | STGM_SHARE_DENY_WRITE, NULL, 0, &next)))
			next = NULL;
		IStorage_Release(folder);
		folder = next;
		at = slash + 1;
	}
	if (folder) {
		if (FAILED(IStorage_OpenStream(folder, at, NULL, STGM_READ | STGM_SHARE_DENY_WRITE, 0, &stream)))
			stream = NULL;
		IStorage_Release(folder);
	}
	release_memory(own);
	if (!stream)
		return NULL;
	if (SUCCEEDED(IStream_Stat(stream, &about, STATFLAG_NONAME)) && !about.cbSize.HighPart && about.cbSize.LowPart < 0x10000000 &&
		(made = allocate(about.cbSize.LowPart + 2))) {
		IStream_Read(stream, made, about.cbSize.LowPart, &got);
		made[got] = 0;
		if (size)
			*size = got;
	}
	IStream_Release(stream);
	return made;
}

static DWORD number_at(const char *bytes, DWORD at)
{
	DWORD value;
	CopyMemory(&value, bytes + at, sizeof value);
	return value;
}

static WORD word_at(const char *bytes, DWORD at)
{
	WORD value;
	CopyMemory(&value, bytes + at, sizeof value);
	return value;
}

/* The numbered values of the book: where its parts are and in which language. */
static void read_settings(book *one)
{
	DWORD size, at, pass;
	char *const bytes = read_part(one, L"#SYSTEM", &size);
	if (!bytes)
		return;
	for (pass = 0; pass < 2; ++pass)
		for (at = 4; at + 4 <= size;) {
			const WORD code = word_at(bytes, at), length = word_at(bytes, at + 2);
			WCHAR **const places[] = {&one->contents, &one->index, &one->home, &one->title, NULL, &one->window};
			const char *const value = bytes + at + 4;
			at += 4 + length;
			if (at > size)
				break;
			if (!pass && code == 4 && length >= 4) {
				WCHAR page[8];
				if (GetLocaleInfoW(number_at(value, 0), LOCALE_IDEFAULTANSICODEPAGE, page, ARRAYSIZE(page)) && StrToIntW(page))
					one->code_page = StrToIntW(page);
			} else if (pass && code < ARRAYSIZE(places) && places[code] && length > 1 && *value && !*places[code]) {
				*places[code] = widen(value, value[length - 1] ? length : -1, one->code_page);
			}
		}
	release_memory(bytes);
}

/* A book that says nothing of its lists or its first page still has them, by the names compilers give. */
static void find_parts(book *one)
{
	static const WCHAR *const first[] = {L"index.htm", L"default.htm", L"index.html", L"default.html", L"start.htm"};
	IEnumSTATSTG *names;
	STATSTG about;
	int index;
	if (SUCCEEDED(IStorage_EnumElements(one->storage, 0, NULL, 0, &names))) {
		while (IEnumSTATSTG_Next(names, 1, &about, NULL) == S_OK) {
			const WCHAR *const kind = PathFindExtensionW(about.pwcsName);
			if (!one->contents && !lstrcmpiW(kind, L".hhc"))
				one->contents = copy_text(about.pwcsName);
			if (!one->index && !lstrcmpiW(kind, L".hhk"))
				one->index = copy_text(about.pwcsName);
			for (index = 0; !one->home && index < ARRAYSIZE(first); ++index)
				if (!lstrcmpiW(about.pwcsName, first[index]))
					one->home = copy_text(about.pwcsName);
			CoTaskMemFree(about.pwcsName);
		}
		IEnumSTATSTG_Release(names);
	}
}

book *open_book(const WCHAR *name)
{
	WCHAR *const path = name ? find_file(name) : NULL;
	archive *reader = NULL;
	book *made = NULL;
	if (!path)
		return NULL;
	if (SUCCEEDED(CoCreateInstance(&archive_class, NULL, CLSCTX_INPROC_SERVER, &archive_face, (void **)&reader)) && (made = allocate(sizeof *made))) {
		if (FAILED(reader->methods->StgOpenStorage(reader, path, NULL, STGM_READ | STGM_SHARE_DENY_WRITE, NULL, 0, &made->storage))) {
			release_memory(made);
			made = NULL;
		}
	}
	if (reader)
		reader->methods->Release(reader);
	if (!made) {
		release_memory(path);
		return NULL;
	}
	made->path = path;
	made->code_page = GetACP();
	read_settings(made);
	find_parts(made);
	made->strings = read_part(made, L"#STRINGS", &made->strings_size);
	return made;
}

void close_book(book *one)
{
	if (!one)
		return;
	IStorage_Release(one->storage);
	release_memory(one->path);
	release_memory(one->contents);
	release_memory(one->index);
	release_memory(one->home);
	release_memory(one->title);
	release_memory(one->window);
	release_memory(one->strings);
	release_memory(one);
}

WCHAR *topic_address(const book *one, const WCHAR *topic)
{
	WCHAR *made;
	SIZE_T size;
	/* A page may be of another book or of none. */
	if (StrStrW(topic, L"::") || (StrChrW(topic, ':') && StrChrW(topic, ':') < topic + StrCSpnW(topic, L"/#?"))) {
		if (StrChrW(topic, ':') > topic + 1 && StrChrW(topic, ':')[1] != ':')
			return copy_text(topic);
		size = lstrlenW(topic) + 16;
		if ((made = allocate(size * sizeof *made))) {
			lstrcpyW(made, L"mk:@MSITStore:");
			lstrcatW(made, topic);
		}
		return made;
	}
	while (!StrCmpNW(topic, L"./", 2))
		topic += 2;
	topic += *topic == '/' || *topic == '\\';
	size = lstrlenW(one->path) + lstrlenW(topic) + 20;
	if ((made = allocate(size * sizeof *made))) {
		lstrcpyW(made, L"mk:@MSITStore:");
		lstrcatW(made, one->path);
		lstrcatW(made, L"::/");
		lstrcatW(made, topic);
	}
	return made;
}

static const char *string_at(const book *one, DWORD at) { return at && one->strings && at < one->strings_size ? one->strings + at : NULL; }
