/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven mshtml component: how a page comes from an address, a stream or a program, and how it goes on to another. */
#include "page.h"
#include <wininet.h>

/* ---- addresses ---- */

/* The place after "res://module/" of an address of a resource. */
static const WCHAR *resource_path(const WCHAR *address)
{
	const WCHAR *at = address + 6, *slash = NULL;
	/* The module may be a whole path, with a drive and slashes of either kind; its name ends the part before the resource. */
	for (; *at && *at != '?' && *at != '#'; ++at)
		if (*at == '/') {
			const WCHAR *dot = at;
			while (dot > address + 6 && dot[-1] != '.' && dot[-1] != '/' && dot[-1] != '\\')
				--dot;
			slash = slash ? slash : at;
			if (dot > address + 6 && dot[-1] == '.' && at - dot <= 4)
				return at + 1;
		}
	return slash ? slash + 1 : at;
}

static BOOL has_scheme(const WCHAR *address)
{
	int length = 0;
	while (IsCharAlphaNumericW(address[length]) || address[length] == '+' || address[length] == '-' || address[length] == '.')
		++length;
	return length > 1 && address[length] == ':';
}

WCHAR *join_address(document *page, const WCHAR *address)
{
	const WCHAR *base = page->base_address ? page->base_address : page->address;
	WCHAR *made;
	DWORD length = 0;
	while (page->outer && (!base || !StrCmpNIW(base, L"about:", 6))) {
		page = page->outer;
		base = page->base_address ? page->base_address : page->address;
	}
	address += StrSpnW(address, L" \t\r\n");
	if (!base || has_scheme(address) || !StrCmpNIW(base, L"about:", 6))
		return copy_text(address);
	if (!StrCmpNIW(base, L"res://", 6)) {
		builder text = {0};
		const WCHAR *const path = resource_path(base), *const last = StrRChrW(path, NULL, '/');
		add_part(&text, base, (int)((*address == '/' || !last ? path : *address == '#' ? base + StrCSpnW(base, L"#") : last + 1) - base));
		add_text(&text, *address == '/' ? address + 1 : address);
		return text.text;
	}
	if (!(made = allocate(4096 * sizeof *made)))
		return NULL;
	if (FAILED(CoInternetCombineUrl(base, address, URL_ESCAPE_SPACES_ONLY, made, 4096, &length, 0)))
		lstrcpynW(made, address, 4096);
	return made;
}

/* ---- bytes and text ---- */

static BYTE *read_stream(IStream *from, DWORD *size)
{
	DWORD room = 0x4000, used = 0, got;
	BYTE *made = allocate(room);
	while (made && SUCCEEDED(IStream_Read(from, made + used, room - used - 2, &got)) && got) {
		used += got;
		if (room - used < 0x1000) {
			BYTE *const grown = resize(made, room * 2);
			if (!grown)
				break;
			made = grown;
			room *= 2;
		}
	}
	*size = used;
	return made;
}

static BYTE *fetch_resource(const WCHAR *address, DWORD *size)
{
	const WCHAR *const path = resource_path(address);
	const int length = (int)(path - address) - 7;
	WCHAR *const file = copy_part(address + 6, length > 0 ? length : 0), *const name = copy_part(path, StrCSpnW(path, L"?#")), *const slash = name ?
		StrChrW(name, '/') : NULL;
	HMODULE library = file ? GetModuleHandleW(file) : NULL;
	const HMODULE loaded = library || !file ? NULL : LoadLibraryExW(file, NULL, LOAD_LIBRARY_AS_DATAFILE);
	HRSRC found = NULL;
	BYTE *made = NULL;
	if (!library)
		library = loaded;
	if (name)
		UrlUnescapeW(name, NULL, NULL, URL_UNESCAPE_INPLACE);
	if (library && name) {
		/* A type may come before the name; numbers stand for themselves. */
		const WCHAR *const own = slash ? slash + 1 : name;
		const WCHAR *kind = (const WCHAR *)RT_HTML;
		const WCHAR *which = *own && !own[StrSpnW(own, L"0123456789")] ? MAKEINTRESOURCEW(StrToIntW(own)) : own;
		if (slash) {
			*slash = 0;
			kind = *name && !name[StrSpnW(name, L"0123456789")] ? MAKEINTRESOURCEW(StrToIntW(name)) : *name == '#' ? MAKEINTRESOURCEW(StrToIntW(name + 1)) : name;
		}
		if (*own == '#')
			which = MAKEINTRESOURCEW(StrToIntW(own + 1));
		found = FindResourceW(library, which, kind);
		if (!found && !slash)
			found = FindResourceW(library, which, (const WCHAR *)RT_RCDATA);
	}
	if (found) {
		*size = SizeofResource(library, found);
		if ((made = allocate(*size + 2)))
			CopyMemory(made, LockResource(LoadResource(library, found)), *size);
	}
	if (loaded)
		FreeLibrary(loaded);
	release_memory(file);
	release_memory(name);
	return made;
}

static const WCHAR *kind_by_name(const WCHAR *address)
{
	static const struct {
		const WCHAR *end, *kind;
	} kinds[] = {{L".txt", L"text/plain"}, {L".gif", L"image/gif"}, {L".jpg", L"image/jpeg"}, {L".jpeg", L"image/jpeg"}, {L".png", L"image/png"},
		{L".bmp", L"image/bmp"}, {L".css", L"text/css"}, {L".js", L"text/javascript"}};
	const int length = StrCSpnW(address, L"?#");
	int index;
	for (index = 0; index < ARRAYSIZE(kinds); ++index) {
		const int own = lstrlenW(kinds[index].end);
		if (length > own && !StrCmpNIW(address + length - own, kinds[index].end, own))
			return kinds[index].kind;
	}
	return L"text/html";
}

BYTE *fetch(const WCHAR *address, DWORD *size, WCHAR **kind)
{
	IStream *stream = NULL;
	BYTE *made = NULL;
	*size = 0;
	if (kind)
		*kind = copy_text(kind_by_name(address));
	if (!StrCmpNIW(address, L"about:", 6)) {
		/* What follows is the page itself, unless it is one of the names. */
		const WCHAR *const text = address + 6;
		char *own;
		if (!StrChrW(text, '<'))
			return allocate(2);
		if ((own = narrow(text, -1))) {
			*size = lstrlenA(own);
			UrlUnescapeA(own, NULL, NULL, URL_UNESCAPE_INPLACE);
			*size = lstrlenA(own);
		}
		if (kind) {
			release_memory(*kind);
			*kind = copy_text(L"text/html; charset=utf-8");
		}
		return (BYTE *)own;
	}
	if (!StrCmpNIW(address, L"res://", 6))
		return fetch_resource(address, size);
	if (SUCCEEDED(URLOpenBlockingStreamW(NULL, address, &stream, 0, NULL)) && stream) {
		made = read_stream(stream, size);
		IStream_Release(stream);
	}
	return made;
}
