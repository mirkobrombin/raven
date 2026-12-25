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
