/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 *
 * t2embed: whether a font may be put into a document, putting it there, and using it from there. */
#include <windows.h>
#include "embedded_by_windows.h"
#include "made_font.h"
#include "measured_lines.h"
#ifndef SHOW_LINES
#include "embedded_fonts_answers.inc"
#endif

typedef ULONG(__cdecl *mover)(void *, void *, ULONG);
typedef struct {
	USHORT size, length;
	USHORT *text;
} root_name;

static LONG(WINAPI *embed)(HDC, ULONG, ULONG, ULONG *, ULONG *, mover, void *, USHORT *, USHORT, USHORT, root_name *);
static LONG(WINAPI *embed_file)(HDC, LPCSTR, USHORT, ULONG, ULONG, ULONG *, ULONG *, mover, void *, USHORT *, USHORT, USHORT, root_name *);
static LONG(WINAPI *load)(HANDLE *, ULONG, ULONG *, ULONG, ULONG *, mover, void *, LPWSTR, LPSTR, root_name *);
static LONG(WINAPI *about)(ULONG, ULONG *, ULONG, ULONG *, mover, void *, root_name *);
static LONG(WINAPI *unload)(HANDLE, ULONG, ULONG *);
static LONG(WINAPI *kind_of)(HDC, ULONG *);
static LONG(WINAPI *enabled)(HDC, BOOL *);
static LONG(WINAPI *enabled_by_name)(LPCSTR, BOOL *);
static LONG(WINAPI *enable)(LPCSTR, BOOL);
static LONG(WINAPI *characters)(HDC, UCHAR *, ULONG, USHORT *, ULONG, ULONG);
static LONG(WINAPI *new_name)(HANDLE *, LPWSTR, LONG, LPSTR, LONG);

static made_font font;
static HDC canvas;

typedef struct {
	BYTE bytes[8192];
	DWORD size, at, calls;
} document;

static document made;

static ULONG __cdecl put(void *context, void *data, ULONG size)
{
	document *const to = context;
	++to->calls;
	if (size > sizeof to->bytes - to->size)
		return 0;
	CopyMemory(to->bytes + to->size, data, size);
	to->size += size;
	return size;
}

static ULONG __cdecl get(void *context, void *data, ULONG size)
{
	document *const from = context;
	const ULONG given = min(size, from->size - from->at);
	++from->calls;
	CopyMemory(data, from->bytes + from->at, given);
	from->at += given;
	return given;
}

static void show_tables(const BYTE *bytes, DWORD size)
{
	const DWORD count = size > 12 ? bytes[4] << 8 | bytes[5] : 0;
	note(" tables %lu", count);
	for (DWORD at = 0; at < count && at < 32 && 28 + at * 16 <= size; ++at) {
		const BYTE *const entry = bytes + 12 + at * 16;
		note(" %c%c", entry[0], entry[1]);
		note("%c%c", entry[2], entry[3]);
		note(":%lu", font_read(entry + 12));
	}
}

/* The head of the embedded form: its sizes, version and flags, what it copies out of the font, and its names. */
static void show_document(const char *what)
{
	const DWORD *const words = (const DWORD *)made.bytes;
	const DWORD data = made.size >= 82 ? words[1] : 0;
	/* How small the compressed form gets depends on who looks for the copies. */
	const BOOL compressed = made.size >= 82 && words[3] & 4;
	note("%s: size %lu whole %d", what, compressed ? made.size - data : made.size, made.size >= 82 && words[0] == made.size);
	if (made.size >= 82 && data < made.size) {
		note(" data %lu version %lx flags %lx weight %lu", compressed ? data * 4 < font.size * 3 : data, words[2], words[3], words[7]);
		note(" charset %u italic %u rights %x magic %x", made.bytes[26], made.bytes[27], *(const WORD *)(made.bytes + 32), *(const WORD *)(made.bytes + 34));
		note(" ranges %lx %lx %lx %lx", words[9], words[10], words[11], words[12]);
		note(" pages %lx", words[13]);
		note(" %lx", words[14]);
		note(" same sum %d", words[15] == font_read(font.bytes + font_read(font.bytes + 12 + 3 * 16 + 8) + 8));
		note("\n names");
		for (DWORD at = 80; at < made.size - data; ++at)
			note(" %x", made.bytes[at]);
		static BYTE plain[sizeof made.bytes];
		for (DWORD at = 0; at < data; ++at)
			plain[at] = made.bytes[made.size - data + at] ^ (words[3] & 0x10000000 ? 0x50 : 0);
		note("\n font as it was %d", data == font.size && RtlEqualMemory(plain, font.bytes, data));
		if (!(words[3] & 4))
			show_tables(plain, data);
	}
	note("\n");
#ifdef SHOW_LINES
	if (made.size >= 82 && words[3] & 4)
		for (DWORD at = 0; at < made.size; at += 32) {
			note("raw");
			for (DWORD each = at; each < min(at + 32, made.size); ++each)
				note(" %02x", made.bytes[each]);
			note("\n");
		}
#endif
}

static HFONT use(const WCHAR *family)
{
	const HFONT handle = CreateFontW(-100, 0, 0, 0, 400, 0, 0, 0, DEFAULT_CHARSET, 0, 0, NONANTIALIASED_QUALITY, 0, family);
	SelectObject(canvas, handle);
	return handle;
}

static void drop(HFONT handle)
{
	SelectObject(canvas, GetStockObject(SYSTEM_FONT));
	DeleteObject(handle);
}

/* The tables of the font in use beside those of the font made here. */
static void show_back(void)
{
	static BYTE table[MADE_ROOM];
	note(" back:");
	for (DWORD at = 0; at < font.tables; ++at) {
		const BYTE *const entry = font.bytes + 12 + at * 16;
		const DWORD size = GetFontData(canvas, *(const DWORD *)entry, 0, table, sizeof table), length = font_read(entry + 12);
		note(" %c%c", entry[0], entry[1]);
		note("%c%c", entry[2], entry[3]);
		note(":%ld", (long)size);
		if (size == length && !RtlEqualMemory(table, font.bytes + font_read(entry + 8), length))
			note("*");
	}
}

static void show_font(const char *what, const WCHAR *family)
{
	WCHAR face[64];
	SIZE size = {0};
	const HFONT handle = use(family);
	GetTextFaceW(canvas, ARRAYSIZE(face), face);
	GetTextExtentPoint32W(canvas, L"ABCDE", 5, &size);
	note("%s", what);
	note(": there %d", !lstrcmpiW(face, family));
	if (!lstrcmpiW(face, family))
		note(" width %ld", size.cx), show_back();
	note("\n");
	drop(handle);
}

static void try_embedding(const char *what, ULONG flags, ULONG charset, USHORT *text, USHORT count, root_name *root)
{
	ULONG private = 77, status = 77;
	ZeroMemory(&made, sizeof made);
	const LONG error = embed(canvas, flags, charset, &private, &status, put, &made, text, count, 0, root);
	note("%s%s", font.hinted ? "hinted " : "", what);
	note(" flags %lx: %lx", flags, error);
	note(" private %lu status %lx calls %d\n", private, status, made.calls != 0);
	if (!error)
		show_document(what);
}

static void try_loading(const char *what, ULONG flags, ULONG license, WCHAR *family, root_name *root)
{
	ULONG private = 77, status = 77;
	HANDLE reference = (HANDLE)77;
	made.at = 0;
	made.calls = 0;
	LONG error = about(1, &private, license, &status, get, &made, root);
	note("%s about: %lx private %lu", what, error, private);
	note(" status %lx read %lu\n", status, made.at);
	private = status = 77;
	made.at = 0;
	error = load(&reference, flags, &private, license, &status, get, &made, family, NULL, root);
	note("%s flags %lx: %lx", what, flags, error);
	note(" private %lu status %lx read all %d reference %d\n", private, status, made.at == made.size, reference != (HANDLE)77);
	if (error)
		return;
	WCHAR name[64] = L"-";
	error = new_name(&reference, name, ARRAYSIZE(name), NULL, 0);
	note(" name %lx", error);
	note(" %d", lstrlenW(name) != 1);
	note("\n");
	show_font(" as it was called", L"Raven Embeds");
	if (family)
		show_font(" as asked", family);
	status = 77;
	error = unload(reference, 0, &status);
	note(" gone: %lx status %lx\n", error, status);
	show_font(" after", family ? family : L"Raven Embeds");
}

static void try_rights(WORD rights)
{
	DWORD count = 0;
	ULONG kind = 77;
	BOOL allowed = 77;
	make_font(&font, L"Raven Embeds", rights);
	const HANDLE held = AddFontMemResourceEx(font.bytes, font.size, NULL, &count);
	const HFONT handle = use(L"Raven Embeds");
	const LONG error = kind_of(canvas, &kind);
	note("rights %x: added %d %lu kind %lx", rights, held != NULL, count, error);
	note(" %lu", kind);
	note(" enabled %lx", enabled(canvas, &allowed));
	note(" %d\n", allowed);
	USHORT text[] = {'A', 'D'};
	try_embedding("whole", 0, 1, NULL, 0, NULL);
	if (!rights || rights & 0x300)
		try_embedding("some", 1, 1, text, 2, NULL);
	drop(handle);
	RemoveFontMemResourceEx(held);
	if (made.size)
		try_loading("loaded", 1, 0, NULL, NULL);
}

static void try_forms(void)
{
	static WCHAR site[] = L"http://useraven.org", renamed[] = L"Raven Was Renamed";
	USHORT text[] = {'A', 'D'};
	root_name root = {sizeof root, sizeof site, (USHORT *)site}, there = {sizeof there, sizeof site, (USHORT *)site}, elsewhere = {sizeof elsewhere, sizeof renamed, (USHORT *)renamed};
	DWORD count = 0;
	make_font(&font, L"Raven Embeds", 0);
	for (int form = 0; form < 9; ++form) {
		static const ULONG flags[] = {0x10000000, 4, 0x10000004, 5, 0x80, 0x84, 1, 4, 5};
		if (form == 7)
			make_font_with(&font, L"Raven Embeds", 0, TRUE);
		const HANDLE held = AddFontMemResourceEx(font.bytes, font.size, NULL, &count);
		const HFONT handle = use(L"Raven Embeds");
		try_embedding("form", flags[form], 1, flags[form] & 1 ? text : NULL, flags[form] & 1 ? 2 : 0, flags[form] & 0x80 ? &root : NULL);
		drop(handle);
		RemoveFontMemResourceEx(held);
		if (made.size) {
			try_loading("form", 1, 0, form == 2 ? renamed : NULL, flags[form] & 0x80 ? &there : NULL);
			if (flags[form] & 0x80)
				try_loading("elsewhere", 1, 0, NULL, &elsewhere);
		}
	}
	try_loading("cut", 1, 0, NULL, NULL);
	made.size -= 100;
	try_loading("cut short", 1, 0, NULL, NULL);
	made.size = 10;
	try_loading("ten bytes", 1, 0, NULL, NULL);
	CopyMemory(made.bytes, embedded_by_windows, made.size = sizeof embedded_by_windows);
	try_loading("compressed by Windows", 1, 0, NULL, NULL);
	for (DWORD at = 300; at < made.size; at += 40)
		made.bytes[at] ^= 0x55;
	ULONG private = 77, status = 77;
	HANDLE reference;
	made.at = 0;
	note("damaged: refused %d\n", load(&reference, 1, &private, 0, &status, get, &made, NULL, NULL, NULL) != 0);
}

static void try_arguments(void)
{
	ULONG private = 77, status = 77, kind = 77;
	BOOL allowed = 77;
	HANDLE reference = NULL;
	USHORT out[8] = {0};
	DWORD count = 0;
	SelectObject(canvas, GetStockObject(SYSTEM_FONT));
	note("a font of points: kind %lx", kind_of(canvas, &kind));
	note(" %lu", kind);
	note(" enabled %lx", enabled(canvas, &allowed));
	note(" %d embed", allowed);
	note(" %lx\n", embed(canvas, 0, 1, &private, &status, put, &made, NULL, 0, 0, NULL));
	const HANDLE held = AddFontMemResourceEx(font.bytes, font.size, NULL, &count);
	const HFONT handle = use(L"Raven Embeds");
	note("nothing: %lx", kind_of(NULL, &kind));
	note(" %lx", kind_of((HDC)0xdeadbee0, &kind));
	note(" %lx", kind_of(canvas, NULL));
	note(" %lx", enabled(NULL, &allowed));
	note(" %lx", enabled(canvas, NULL));
	note(" %lx", enabled_by_name(NULL, &allowed));
	note(" %lx", enabled_by_name("Raven Embeds", NULL));
	note(" %lx\n", enable(NULL, TRUE));
	note("embed: %lx", embed(NULL, 0, 1, &private, &status, put, &made, NULL, 0, 0, NULL));
	note(" %lx", embed(canvas, 0, 1, &private, &status, NULL, &made, NULL, 0, 0, NULL));
	note(" %lx", embed(canvas, 0, 1, NULL, &status, put, &made, NULL, 0, 0, NULL));
	note(" %lx", embed(canvas, 0, 1, &private, NULL, put, &made, NULL, 0, 0, NULL));
	note(" %lx", embed(canvas, 0, 9, &private, &status, put, &made, NULL, 0, 0, NULL));
	note(" %lx", embed(canvas, 1, 1, &private, &status, put, &made, NULL, 0, 0, NULL));
	note(" %lx\n", embed(canvas, 0x80, 1, &private, &status, put, &made, NULL, 0, 0, NULL));
	ZeroMemory(&made, sizeof made);
	embed(canvas, 0, 1, &private, &status, put, &made, NULL, 0, 0, NULL);
	note("load: %lx", load(NULL, 1, &private, 0, &status, get, &made, NULL, NULL, NULL));
	made.at = 0;
	note(" %lx", load(&reference, 1, NULL, 0, &status, get, &made, NULL, NULL, NULL));
	made.at = 0;
	note(" %lx", load(&reference, 1, &private, 0, NULL, get, &made, NULL, NULL, NULL));
	made.at = 0;
	note(" %lx", load(&reference, 1, &private, 0, &status, NULL, &made, NULL, NULL, NULL));
	note(" %lx\n", unload(NULL, 0, &status));
	/* The names somebody switched off, whose list Windows keeps. */
	for (int step = 0; step < 4; ++step) {
		allowed = 77;
		if (step)
			note("switch %lx ", enable("Raven Embeds", step != 1));
		note("by name %lx", enabled_by_name(step == 3 ? "Nobody Has It" : "raven embeds", &allowed));
		note(" %d", allowed);
		note(" by font %lx", enabled(canvas, &allowed));
		note(" %d", allowed);
		note(" kind %lx", kind_of(canvas, &kind));
		note(" %lu embed", kind);
		note(" %lx\n", embed(canvas, 0, 1, &private, &status, put, &made, NULL, 0, 0, NULL));
	}
	UCHAR letters[] = {'A', 'z', 0x80, 0xe9};
	note("characters %lx", characters(canvas, letters, 4, out, 4, 0));
	note(" %x %x %x %x\n", out[0], out[1], out[2], out[3]);
	drop(handle);
	RemoveFontMemResourceEx(held);
}

static void try_file(void)
{
	char path[MAX_PATH];
	ULONG private = 77, status = 77;
	DWORD written;
	GetTempPathA(ARRAYSIZE(path) - 20, path);
	lstrcatA(path, "raven-embeds.ttf");
	const HANDLE file = CreateFileA(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
	WriteFile(file, font.bytes, font.size, &written, NULL);
	CloseHandle(file);
	ZeroMemory(&made, sizeof made);
	const LONG error = embed_file(canvas, path, 0, 0, 1, &private, &status, put, &made, NULL, 0, 0, NULL);
	note("file: %lx private %lu status %lx\n", error, private, status);
	if (!error)
		show_document("file");
	note("no file: %lx\n", embed_file(canvas, "C:\\nobody has it.ttf", 0, 0, 1, &private, &status, put, &made, NULL, 0, 0, NULL));
	DeleteFileA(path);
}

void raven_entry(void)
{
#ifndef SHOW_LINES
	measured_sums = answers;
	measured_count = ARRAYSIZE(answers);
#endif
	const HMODULE library = LoadLibraryA("t2embed.dll");
	const struct {
		const char *name;
		void *call;
	} names[] = {{"TTEmbedFont", &embed}, {"TTEmbedFontFromFileA", &embed_file}, {"TTLoadEmbeddedFont", &load}, {"TTGetEmbeddedFontInfo", &about}, {"TTDeleteEmbeddedFont", &unload},
		{"TTGetEmbeddingType", &kind_of}, {"TTIsEmbeddingEnabled", &enabled}, {"TTIsEmbeddingEnabledForFacename", &enabled_by_name}, {"TTEnableEmbeddingForFacename", &enable},
		{"TTCharToUnicode", &characters}, {"TTGetNewFontName", &new_name}};
	for (int at = 0; at < ARRAYSIZE(names); ++at)
		if (!(*(FARPROC *)names[at].call = GetProcAddress(library, names[at].name)))
			note("no %s\n", names[at].name);
	canvas = CreateCompatibleDC(NULL);
	static const WORD rights[] = {0, 2, 4, 8, 6, 12, 1, 0x100, 0x200, 0x104};
	for (int at = 0; at < ARRAYSIZE(rights); ++at)
		try_rights(rights[at]);
	try_forms();
	try_arguments();
	try_file();
	DeleteDC(canvas);
	measured_end();
}
