/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 *
 * Small functions of many system libraries, each with what it takes, what it refuses and how. */
#define COBJMACROS
#define INITGUID
#include <windows.h>
#include <winternl.h>
#include <windns.h>
#include <lm.h>
#include <ole2.h>
#include <oledlg.h>
#include <icm.h>
#include <perflib.h>
#include <pdh.h>
#include <GL/gl.h>
#include <GL/glu.h>
#include "measured_lines.h"
#ifndef SHOW_LINES
#include "small_calls_answers.inc"
#endif

/* perflib.h keeps these from programs made for older systems. */
#ifndef PERF_COUNTERSET_MULTI_INSTANCES
#define PERF_COUNTERSET_SINGLE_INSTANCE 0
#define PERF_COUNTERSET_MULTI_INSTANCES 2
#endif
#ifndef PERF_ATTRIB_BY_REFERENCE
#define PERF_ATTRIB_BY_REFERENCE 1
#endif

/* LCS_sRGB and LCS_WINDOWS_COLOR_SPACE. */
#define COMMON_SPACE 0x73524742
#define SYSTEM_SPACE 0x57696e20

DEFINE_GUID(own_provider, 0x5d4a2e10, 0x7a11, 0x4c55, 0x9a, 0x01, 0x10, 0x20, 0x30, 0x40, 0x50, 0x60);
DEFINE_GUID(first_set, 0x5d4a2e11, 0x7a11, 0x4c55, 0x9a, 0x01, 0x10, 0x20, 0x30, 0x40, 0x50, 0x60);
DEFINE_GUID(second_set, 0x5d4a2e12, 0x7a11, 0x4c55, 0x9a, 0x01, 0x10, 0x20, 0x30, 0x40, 0x50, 0x60);

static void *entry(const char *library, const char *name)
{
	void *found = (void *)GetProcAddress(LoadLibraryA(library), name);
	if (!found)
		note("no %s\n", name);
	return found;
}

/* ---- blocks of the network functions ---- */

static void show_blocks(void)
{
	void *block = NULL, *moved;
	DWORD size = 77;
	NET_API_STATUS status = NetApiBufferAllocate(10, &block);
	FillMemory(block, 10, 0x5a);
	note("allocate %lu\n", status);
	status = NetApiBufferSize(block, &size);
	note("size %lu %lu\n", status, size);
	moved = NULL;
	status = NetApiBufferReallocate(block, 100, &moved);
	note("larger %lu", status);
	note(" %d %d\n", moved != NULL, ((BYTE *)moved)[9]);
	status = NetApiBufferSize(moved, &size);
	note("size %lu %lu\n", status, size);
	block = moved;
	status = NetApiBufferReallocate(block, 0, &moved);
	note("to nothing %lu %d\n", status, moved != NULL);
	status = NetApiBufferReallocate(NULL, 16, &moved);
	note("from nothing %lu", status);
	note(" %d\n", moved != NULL);
	status = NetApiBufferFree(moved);
	note("free %lu\n", status);
	status = NetApiBufferSize(NULL, &size);
	note("size of nothing %lu\n", status);
	block = (void *)1;
	status = NetApiBufferAllocate(0, &block);
	note("allocate nothing %lu", status);
	note(" %d\n", block != NULL);
	status = NetApiBufferFree(NULL);
	note("free nothing %lu\n", status);
}

/* ---- records of the name service ---- */

static void show_records(void)
{
	static WCHAR lower[] = L"localhost", upper[] = L"LOCALHOST", other[] = L"example", dotted[] = L"localhost.", text_one[] = L"one", text_two[] = L"ONE";
	DNS_RECORDW first = {NULL, lower, DNS_TYPE_A, sizeof(DNS_A_DATA), {0}, 1200, 0, {{0x01020304}}}, second = first, third = first;
	DNS_RECORDW *more = NULL, *less = NULL;
	int same;
#define SAME(what) \
	do { \
		same = DnsRecordCompare((DNS_RECORD *)&first, (DNS_RECORD *)&second); \
		note("record, " what ": %d\n", same); \
	} while (0)
	SAME("equal");
	second.pName = upper;
	SAME("other case");
	second.pName = dotted;
	SAME("dot at the end");
	second.pName = other;
	SAME("other name");
	second.pName = lower;
	second.dwTtl = 5;
	SAME("other time");
	second.Flags.S.Section = DnsSectionAnswer;
	SAME("other section");
	second.Flags.DW = 0;
	second.wType = DNS_TYPE_AAAA;
	SAME("other type");
	second.wType = DNS_TYPE_A;
	second.Data.A.IpAddress = 1;
	SAME("other address");
	second.wDataLength = 2;
	SAME("shorter data");
	first.wType = second.wType = DNS_TYPE_CNAME;
	first.wDataLength = second.wDataLength = sizeof(DNS_PTR_DATAW);
	first.Data.PTR.pNameHost = lower;
	second.Data.PTR.pNameHost = upper;
	SAME("target of another case");
	second.Data.PTR.pNameHost = other;
	SAME("other target");
	first.wType = second.wType = DNS_TYPE_MX;
	first.wDataLength = second.wDataLength = sizeof(DNS_MX_DATAW);
	first.Data.MX.pNameExchange = second.Data.MX.pNameExchange = lower;
	first.Data.MX.wPreference = 10;
	second.Data.MX.wPreference = 20;
	SAME("other preference");
	second.Data.MX.wPreference = 10;
	SAME("same exchange");
	first.wType = second.wType = DNS_TYPE_TEXT;
	first.Data.TXT.dwStringCount = second.Data.TXT.dwStringCount = 1;
	first.wDataLength = second.wDataLength = sizeof(DNS_TXT_DATAW);
	first.Data.TXT.pStringArray[0] = text_one;
	second.Data.TXT.pStringArray[0] = text_two;
	SAME("text of another case");
	second.Data.TXT.pStringArray[0] = text_one;
	SAME("same text");

	ZeroMemory(&first.Data, sizeof first.Data);
	first.wType = DNS_TYPE_A;
	first.wDataLength = sizeof(DNS_A_DATA);
	first.Data.A.IpAddress = 0x01020304;
	first.Flags.S.CharSet = DnsCharSetUnicode;
	second = third = first;
	first.pNext = &second;
	second.Data.A.IpAddress = 5;
	third.Data.A.IpAddress = 6;
#define SETS(what, one, two) \
	do { \
		more = less = (DNS_RECORDW *)1; \
		same = DnsRecordSetCompare((DNS_RECORD *)(one), (DNS_RECORD *)(two), (DNS_RECORD **)&more, (DNS_RECORD **)&less); \
		note("sets, " what ": %d", same); \
		note(" %d %d", more == (DNS_RECORDW *)1 ? 9 : more ? (int)more->Data.A.IpAddress : 0, more && more != (DNS_RECORDW *)1 && more->pNext); \
		note(" %d %d\n", less == (DNS_RECORDW *)1 ? 9 : less ? (int)less->Data.A.IpAddress : 0, less && less != (DNS_RECORDW *)1 && less->pNext); \
	} while (0)
	SETS("same", &first, &first);
	SETS("one more", &first, &second);
	SETS("one less", &second, &first);
	SETS("other", &first, &third);
	SETS("nothing on the right", &first, NULL);
	SETS("nothing on the left", NULL, &first);
	SETS("nothing", NULL, NULL);
	same = DnsRecordSetCompare((DNS_RECORD *)&first, (DNS_RECORD *)&second, NULL, NULL);
	note("sets without differences: %d\n", same);
	second.pNext = &third;
	DNS_RECORD *(WINAPI *detach)(DNS_RECORD *) = entry("dnsapi.dll", "DnsRecordSetDetach");
	DNS_RECORD *last = detach((DNS_RECORD *)&first);
	note("detached: %d %d", last == (DNS_RECORD *)&third, first.pNext == &second);
	note(" %d\n", second.pNext != NULL);
	last = detach(NULL);
	note("detached from nothing: %d\n", last != NULL);
}

/* ---- room on a disk ---- */

static void show_disk(void)
{
	HRESULT (WINAPI *narrow)(LPCSTR, DISK_SPACE_INFORMATION *) = entry("kernel32.dll", "GetDiskSpaceInformationA");
	HRESULT (WINAPI *wide)(LPCWSTR, DISK_SPACE_INFORMATION *) = entry("kernel32.dll", "GetDiskSpaceInformationW");
	static const char *const places[] = {"Q:\\", "", NULL, "C:\\windows\\", "C:\\windows", "C:\\", "C:", "C:\\nothing here\\"};
	DISK_SPACE_INFORMATION room;
	HRESULT status;
	if (!narrow || !wide)
		return;
	for (int at = 0; at < ARRAYSIZE(places); ++at) {
		ZeroMemory(&room, sizeof room);
		status = narrow(places[at], &room);
		note("disk %d: %08lx", at, status);
		ULARGE_INTEGER mine = {{0}}, all = {{0}}, left = {{0}};
		if (SUCCEEDED(status) && GetDiskFreeSpaceExA(places[at], &mine, &all, &left))
			note(" %d", room.ActualTotalAllocationUnits * room.SectorsPerAllocationUnit * room.BytesPerSector == all.QuadPart);
		note(" %lu %lu\n", room.SectorsPerAllocationUnit, room.BytesPerSector);
	}
	status = wide(L"C:\\", NULL);
	note("disk nowhere: %08lx\n", status);
}

/* ---- atoms ---- */

static void show_atoms(void)
{
	NTSTATUS (WINAPI *add)(const WCHAR *, ULONG, USHORT *) = entry("ntdll.dll", "NtAddAtom");
	NTSTATUS (WINAPI *ask)(USHORT, int, void *, ULONG, ULONG *) = entry("ntdll.dll", "NtQueryInformationAtom");
	NTSTATUS (WINAPI *drop)(USHORT) = entry("ntdll.dll", "NtDeleteAtom");
	struct {
		USHORT uses, flags, length;
		WCHAR text[64];
	} about;
	USHORT atom = 0;
	ULONG size;
	NTSTATUS status = add(L"Raven Small Atom", 32, &atom);
	note("atom %08lx\n", status);
	add(L"Raven Small Atom", 32, &atom);
	static const ULONG rooms[] = {0, 6, 8, 20, 37, 38, 40, sizeof about};
	for (int at = 0; at < ARRAYSIZE(rooms); ++at) {
		FillMemory(&about, sizeof about, 0xcc);
		size = 77;
		status = ask(atom, 0, &about, rooms[at], &size);
		note("room %lu: %08lx", rooms[at], status);
		note(" %lu, %d", size, about.uses);
		note(" %d %d", about.flags, about.length);
		note(" %x %x\n", about.text[0], about.text[16]);
	}
	size = 77;
	status = ask(5, 0, &about, sizeof about, &size);
	note("number: %08lx", status);
	note(" %lu, %d", size, about.uses);
	note(" %d %d", about.flags, about.length);
	note(" %x %x\n", about.text[0], about.text[1]);
	status = ask(0, 0, &about, sizeof about, &size);
	note("no atom: %08lx\n", status);
	status = ask(0xcfff, 0, &about, sizeof about, &size);
	note("unknown atom: %08lx\n", status);
	status = ask(atom, 1, &about, sizeof about, &size);
	note("table: %08lx\n", status);
	status = ask(atom, 2, &about, sizeof about, &size);
	note("other class: %08lx\n", status);
	status = ask(atom, 0, &about, sizeof about, NULL);
	note("without a size: %08lx\n", status);
	status = drop(atom);
	note("drop: %08lx", status);
	status = drop(atom);
	note(" %08lx", status);
	status = drop(atom);
	note(" %08lx\n", status);
}

/* ---- drawing ---- */

static void show_drawing(void)
{
	int (WINAPI *get)(HDC, DWORD) = entry("gdi32.dll", "GetRelAbs");
	int (WINAPI *set)(HDC, int) = entry("gdi32.dll", "SetRelAbs");
	DEVMODEW *(WINAPI *widened)(const DEVMODEA *) = entry("gdi32.dll", "GdiConvertToDevmodeW");
	HDC dc = CreateCompatibleDC(NULL);
	int value;
	if (get && set) {
		value = get(dc, 0);
		note("relative %d", value);
		value = set(dc, RELATIVE);
		note(" %d", value);
		value = get(dc, 0);
		note(" %d", value);
		value = set(dc, 3);
		note(" %d", value);
		value = get(dc, 0);
		note(" %d", value);
		value = get(NULL, 0);
		note(" %d\n", value);
	}
	if (widened) {
		static const WORD sizes[] = {0, 40, 72, 100, 124, 148, 156, 200};
		for (int at = 0; at < ARRAYSIZE(sizes); ++at) {
			struct {
				DEVMODEA mode;
				BYTE more[100];
			} from;
			FillMemory(&from, sizeof from, 0x11);
			lstrcpyA((char *)from.mode.dmDeviceName, "device \xe9");
			lstrcpyA((char *)from.mode.dmFormName, "form");
			from.mode.dmSize = sizes[at];
			from.mode.dmDriverExtra = 8;
			DEVMODEW *to = widened(&from.mode);
			note("mode %d:", sizes[at]);
			if (!to) {
				note(" none\n");
				continue;
			}
			note(" %d %d", to->dmSize, to->dmDriverExtra);
			note(" %d", (int)HeapSize(GetProcessHeap(), 0, to));
			note(" %lx %x", to->dmFields, to->dmDeviceName[7]);
			if (to->dmSize > FIELD_OFFSET(DEVMODEW, dmBitsPerPel))
				note(" %x %x", to->dmFormName[0], to->dmLogPixels);
			note(" %x\n", *((BYTE *)to + to->dmSize));
			HeapFree(GetProcessHeap(), 0, to);
		}
	}
	HFONT font = CreateFontA(-20, 0, 0, 0, 400, 0, 0, 0, ANSI_CHARSET, 0, 0, 0, 0, "Arial");
	SelectObject(dc, font);
	ABC narrow[256], wide[256];
	static const UINT spans[][2] = {{'A', 'Z'}, {0x80, 0xff}, {'Z', 'A'}, {250, 260}, {0x141, 0x142}, {0, 0}};
	for (int at = 0; at < ARRAYSIZE(spans); ++at) {
		ZeroMemory(narrow, sizeof narrow);
		SetLastError(0);
		value = GetCharABCWidthsA(dc, spans[at][0], spans[at][1], narrow);
		note("widths %x: %d", spans[at][0], value);
		BOOL same = TRUE;
		for (UINT letter = spans[at][0]; value && letter <= spans[at][1] && letter < 256; ++letter) {
			const char one = (char)letter;
			WCHAR as;
			MultiByteToWideChar(1252, 0, &one, 1, &as, 1);
			GetCharABCWidthsW(dc, as, as, wide);
			same = same && !memcmp(wide, narrow + letter - spans[at][0], sizeof(ABC));
		}
		note(" %d\n", same);
	}
	value = GetCharABCWidthsA(dc, 'A', 'B', NULL);
	note("widths nowhere: %d\n", value);
	value = GetCharABCWidthsA(NULL, 'A', 'B', narrow);
	note("widths of nothing: %d\n", value);
	DeleteDC(dc);
	DeleteObject(font);
}

/* ---- pictures of another size ---- */

static void show_scaled(void)
{
	GLint (WINAPI *scale)(GLenum, GLint, GLint, GLenum, const void *, GLint, GLint, GLenum, void *) = entry("glu32.dll", "gluScaleImage");
	HGLRC (WINAPI *create)(HDC) = entry("opengl32.dll", "wglCreateContext");
	BOOL (WINAPI *make)(HDC, HGLRC) = entry("opengl32.dll", "wglMakeCurrent");
	void (WINAPI *store)(GLenum, GLint) = entry("opengl32.dll", "glPixelStorei");
	static BYTE from[256], to[1024];
	static USHORT words[64];
	static float reals[256];
	for (int at = 0; at < 256; ++at) {
		from[at] = (BYTE)(at * at * 7 + at * 13);
		reals[at] = at * 0.5f - 20;
	}
	GLint error = scale(GL_RGBA, 1, 1, GL_UNSIGNED_BYTE, from, 2, 2, GL_UNSIGNED_BYTE, to);
	note("without a context %x\n", error);
	HWND window = CreateWindowA("static", "", WS_POPUP, 0, 0, 40, 40, NULL, NULL, NULL, NULL);
	HDC dc = GetDC(window);
	PIXELFORMATDESCRIPTOR format = {sizeof format, 1, PFD_DRAW_TO_WINDOW | PFD_SUPPORT_OPENGL | PFD_DOUBLEBUFFER, PFD_TYPE_RGBA, 24};
	SetPixelFormat(dc, ChoosePixelFormat(dc, &format), &format);
	HGLRC context = create(dc);
	if (!make(dc, context)) {
		note("no context\n");
		return;
	}
	store(GL_UNPACK_ALIGNMENT, 1);
	store(GL_PACK_ALIGNMENT, 1);
	static const struct {
		GLenum format;
		GLint width, height, parts;
		GLenum type;
		GLint to_width, to_height;
		GLenum to_type;
	} cases[] = {
		{GL_RGBA, 0, 0, 4, GL_UNSIGNED_BYTE, 2, 2, GL_UNSIGNED_BYTE}, {GL_RGBA, -1, 1, 4, GL_UNSIGNED_BYTE, 2, 2, GL_UNSIGNED_BYTE},
		{GL_RGBA, 1, 1, 4, GL_UNSIGNED_BYTE, 2, -2, GL_UNSIGNED_BYTE}, {0x7777, 1, 1, 4, GL_UNSIGNED_BYTE, 2, 2, GL_UNSIGNED_BYTE},
		{GL_RGBA, 1, 1, 4, 0x7777, 2, 2, GL_UNSIGNED_BYTE}, {GL_RGBA, 1, 1, 4, GL_UNSIGNED_BYTE, 2, 2, 0x8032},
		{GL_RGBA, 4, 4, 4, GL_UNSIGNED_BYTE, 4, 4, GL_UNSIGNED_BYTE}, {GL_RGB, 4, 4, 3, GL_UNSIGNED_BYTE, 2, 2, GL_UNSIGNED_BYTE},
		{GL_RGB, 4, 4, 3, GL_UNSIGNED_BYTE, 8, 8, GL_UNSIGNED_BYTE}, {GL_LUMINANCE, 8, 4, 1, GL_UNSIGNED_BYTE, 3, 3, GL_UNSIGNED_BYTE},
		{GL_LUMINANCE, 5, 3, 1, GL_UNSIGNED_BYTE, 7, 2, GL_UNSIGNED_BYTE}, {GL_LUMINANCE_ALPHA, 3, 3, 2, GL_BYTE, 4, 2, GL_BYTE},
		{GL_RED, 6, 1, 1, GL_UNSIGNED_SHORT, 2, 1, GL_UNSIGNED_SHORT}, {GL_RGBA, 2, 2, 4, GL_UNSIGNED_BYTE, 5, 5, GL_UNSIGNED_SHORT},
		{GL_ALPHA, 4, 4, 1, GL_FLOAT, 2, 3, GL_SHORT}, {GL_RGB, 2, 2, 3, GL_UNSIGNED_BYTE, 1, 1, 0x8363}, {GL_COLOR_INDEX, 4, 4, 1, GL_UNSIGNED_BYTE, 2, 2, GL_UNSIGNED_BYTE},
	};
	for (int at = 0; at < ARRAYSIZE(cases); ++at) {
		ZeroMemory(to, sizeof to);
		error = scale(cases[at].format, cases[at].width, cases[at].height, cases[at].type, cases[at].type == GL_FLOAT ? (void *)reals : from, cases[at].to_width,
			cases[at].to_height, cases[at].to_type, to);
		note("scaled %d: %x", at, error);
		const int bytes = cases[at].to_width * cases[at].to_height * cases[at].parts * (cases[at].to_type == GL_UNSIGNED_SHORT || cases[at].to_type == GL_SHORT ? 2 : 1);
		for (int byte = 0; !error && byte < bytes; ++byte)
			note(" %02x", to[byte]);
		note("\n");
	}
	make(NULL, NULL);
	ReleaseDC(window, dc);
	DestroyWindow(window);
}

/* ---- the verbs of an object in a menu ---- */

static void show_menu(const char *what, HMENU menu)
{
	const int count = GetMenuItemCount(menu);
	note("%s: %d items\n", what, count);
	for (int at = 0; at < count; ++at) {
		WCHAR text[80] = L"";
		char narrow[80];
		MENUITEMINFOW about = {sizeof about, MIIM_STATE | MIIM_ID | MIIM_SUBMENU | MIIM_TYPE};
		about.dwTypeData = text;
		about.cch = ARRAYSIZE(text);
		GetMenuItemInfoW(menu, at, TRUE, &about);
		WideCharToMultiByte(CP_ACP, 0, text, -1, narrow, sizeof narrow, NULL, NULL);
		note(" %x %x", about.fType, about.fState);
		note(" %u %d", about.hSubMenu ? 0 : about.wID, about.hSubMenu != NULL);
		note(" '%s'\n", narrow);
		if (about.hSubMenu)
			show_menu("inside", about.hSubMenu);
	}
}

static void show_verbs(void)
{
	HMENU menu, inside;
	BOOL done;
	inside = (HMENU)1;
	done = OleUIAddVerbMenuW(NULL, NULL, NULL, 0, 0, 0, FALSE, 0, &inside);
	note("verbs nowhere %d %d\n", done, inside != NULL);
	menu = CreatePopupMenu();
	AppendMenuW(menu, MF_STRING, 1, L"first");
	AppendMenuW(menu, MF_STRING, 2, L"second");
	done = OleUIAddVerbMenuW(NULL, NULL, menu, 1, 10, 20, FALSE, 0, NULL);
	note("verbs without a place %d\n", done);
	show_menu("then", menu);
	inside = (HMENU)1;
	done = OleUIAddVerbMenuW(NULL, NULL, menu, 1, 10, 20, FALSE, 0, &inside);
	note("verbs of nothing %d %d\n", done, inside != NULL);
	show_menu("then", menu);
	done = OleUIAddVerbMenuW(NULL, L"thing", menu, 1, 10, 20, FALSE, 0, &inside);
	note("verbs of a name %d %d\n", done, inside != NULL);
	show_menu("then", menu);
	done = OleUIAddVerbMenuW(NULL, L"thing", menu, 5, 10, 20, TRUE, 30, &inside);
	note("verbs past the end %d %d\n", done, inside != NULL);
	show_menu("then", menu);
	IOleObject *object = NULL;
	static const CLSID nobody = {0x11111111, 0, 0, {0x22, 0x22, 0x44, 0x44, 0x44, 0x44, 0x44, 0x44}};
	HRESULT status = OleCreateDefaultHandler(&nobody, NULL, &IID_IOleObject, (void **)&object);
	note("object %08lx\n", status);
	if (SUCCEEDED(status)) {
		done = OleUIAddVerbMenuW(object, L"thing", menu, 0, 10, 20, TRUE, 30, &inside);
		note("verbs of an unknown class %d %d\n", done, inside != NULL);
		show_menu("then", menu);
		IOleObject_Release(object);
	}
	DestroyMenu(menu);
	static const char *const verbs[][2] = {{"0", "&Edit,0,2"}, {"1", "&Open,0,2"}, {"2", "&Hide,0,1"}, {"-3", "&Gone,0,0"}, {"4", "&Play,0,3"}, {"5", "&Gray,1,2"}};
	static const char *const verb_sets[] = {"0", "1", "01", "20", "3", "013", "0145", "5", "015", "45", "10"};
	for (int set = 0; set < ARRAYSIZE(verb_sets); ++set) {
		const CLSID own = {0x5d4a2e13, 0x7a11, 0x4c55, {0x9a, 0x01, 0x10, 0x20, 0x30, 0x40, 0x50, (BYTE)set}};
		char key[96], more[128];
		wsprintfA(key, "Software\\Classes\\CLSID\\{5D4A2E13-7A11-4C55-9A01-1020304050%02X}", set);
		RegSetValueA(HKEY_CURRENT_USER, key, REG_SZ, "Whole Name", 10);
		wsprintfA(more, "%s\\AuxUserType\\2", key);
		if (set != 1)
			RegSetValueA(HKEY_CURRENT_USER, more, REG_SZ, "Short", 5);
		for (const char *verb = verb_sets[set]; *verb; ++verb) {
			wsprintfA(more, "%s\\Verb\\%s", key, verbs[*verb - '0'][0]);
			RegSetValueA(HKEY_CURRENT_USER, more, REG_SZ, verbs[*verb - '0'][1], lstrlenA(verbs[*verb - '0'][1]));
		}
		status = OleCreateDefaultHandler(&own, NULL, &IID_IOleObject, (void **)&object);
		if (FAILED(status))
			break;
		for (int way = 0; way < 4; ++way) {
			menu = CreatePopupMenu();
			AppendMenuW(menu, MF_STRING, 1, L"first");
			inside = (HMENU)1;
			done = OleUIAddVerbMenuW(object, way & 2 ? NULL : L"thing", menu, 1, 10, way == 3 ? 11 : 0, way & 1, 30, &inside);
			note("verbs %s", verb_sets[set]);
			note(" %d: %d %d\n", way, done, inside != NULL);
			show_menu("then", menu);
			DestroyMenu(menu);
		}
		IOleObject_Release(object);
		RegDeleteTreeA(HKEY_CURRENT_USER, key);
	}
}

/* ---- names of folders on the web ---- */

static void show_web_names(void)
{
	DWORD (WINAPI *to_web)(LPCWSTR, LPWSTR, DWORD *) = entry("netapi32.dll", "DavGetHTTPFromUNCPath");
	DWORD (WINAPI *to_share)(LPCWSTR, LPWSTR, DWORD *) = entry("netapi32.dll", "DavGetUNCFromHTTPPath");
	static const WCHAR *const shares[] = {L"", L"c:\\", L"\\\\", L"\\\\c", L"\\\\.\\C:", L"\\\\?\\C:", L"\\\\server", L"\\\\server\\", L"\\\\server\\folder", L"\\\\server\\folder\\",
		L"\\\\server@80\\folder", L"\\\\server@81\\folder", L"\\\\server@ssl\\folder", L"\\\\server@SSL\\folder", L"\\\\server@ssl@443\\folder", L"\\\\server@ssl@99\\folder",
		L"\\\\server@SSL@99\\folder\\sub", L"\\\\server\\DavWWWRoot\\folder", L"\\\\server\\DavWWWRoot", L"\\\\server@99@ssl\\folder", L"\\\\server@\\folder",
		L"\\\\server\\folder/sub", L"\\\\server@65537\\folder"};
	static const WCHAR *const webs[] = {L"", L"http://", L"http://server", L"http://server/", L"http://server/folder", L"https://server/folder", L"http://server:80/folder",
		L"http://server:81/folder", L"https://server:443/folder", L"https://server:99/folder", L"https://server:99/folder/", L"https://server:99/folder/sub", L"ftp://server/folder",
		L"HTTP://server/folder", L"http:server", L"http://server:/folder", L"http://server/folder\\sub", L"http:////server"};
	for (int kind = 0; kind < 2; ++kind) {
		DWORD (WINAPI *call)(LPCWSTR, LPWSTR, DWORD *) = kind ? to_share : to_web;
		if (!call)
			continue;
		for (int at = 0; at < (kind ? (int)ARRAYSIZE(webs) : (int)ARRAYSIZE(shares)); ++at) {
			WCHAR out[128] = L"-";
			char narrow[128];
			DWORD size = ARRAYSIZE(out);
			const DWORD error = call(kind ? webs[at] : shares[at], out, &size);
			WideCharToMultiByte(CP_ACP, 0, out, -1, narrow, sizeof narrow, NULL, NULL);
			note("web %d %d: %lu", kind, at, error);
			note(" %lu '%s'\n", size, narrow);
		}
		WCHAR out[128];
		DWORD size = 3, error = call(kind ? L"http://server/folder" : L"\\\\server\\folder", out, &size);
		note("web %d small: %lu", kind, error);
		note(" %lu\n", size);
		size = 20;
		error = call(kind ? L"http://server/folder" : L"\\\\server\\folder", NULL, &size);
		note("web %d nowhere: %lu", kind, error);
		note(" %lu\n", size);
		error = call(NULL, out, &size);
		note("web %d nothing: %lu\n", kind, error);
	}
}

/* ---- colour profiles ---- */

static void show_profiles(void)
{
	char name[MAX_PATH] = "-", again[MAX_PATH];
	DWORD size = sizeof name;
	BOOL done = GetStandardColorSpaceProfileA(NULL, COMMON_SPACE, name, &size);
	note("standard %d", done);
	note(", %d", size == (DWORD)lstrlenA(name) + 1);
	note(" %d", GetFileAttributesA(name) != INVALID_FILE_ATTRIBUTES);
	note("\n");
	const char *last = name;
	for (const char *at = name; *at; ++at)
		if (*at == '\\')
			last = at + 1;
	lstrcpynA(again, last, sizeof again);
	CharLowerA(again);
	note("named %s\n", again);
	static const DWORD spaces[] = {0, SYSTEM_SPACE, LCS_CALIBRATED_RGB, 12, ~0u};
	for (int at = 0; at < ARRAYSIZE(spaces); ++at) {
		size = sizeof name;
		SetLastError(0);
		done = GetStandardColorSpaceProfileA(NULL, spaces[at], name, &size);
		note("space %lx: %d", spaces[at], done);
		note(" %lu\n", done ? 0 : GetLastError());
	}
	size = 0;
	SetLastError(0);
	done = GetStandardColorSpaceProfileA(NULL, COMMON_SPACE, name, &size);
	note("no room %d", done);
	note(" %lu", GetLastError());
	note(" %d\n", size > 10);
	SetLastError(0);
	size = 1;
	done = GetStandardColorSpaceProfileA(NULL, COMMON_SPACE, NULL, &size);
	note("nowhere %d", done);
	note(" %lu", GetLastError());
	note(" %d\n", size > 10);
	SetLastError(0);
	done = GetStandardColorSpaceProfileA(NULL, COMMON_SPACE, name, NULL);
	note("no size %d", done);
	note(" %lu", GetLastError());
	note("\n");
	SetLastError(0);
	size = sizeof name;
	done = GetStandardColorSpaceProfileA("machine", COMMON_SPACE, name, &size);
	note("another machine %d", done);
	note(" %lu", GetLastError());
	note("\n");

	ENUMTYPEA wanted = {sizeof wanted, ENUM_TYPE_VERSION};
	static BYTE names[65536];
	DWORD count = 77;
	size = 0;
	SetLastError(0);
	done = EnumColorProfilesA(NULL, &wanted, NULL, &size, &count);
	note("profiles %d", done);
	note(" %lu", GetLastError());
	note(" %d %d\n", size > 0, count > 0);
	size = sizeof names;
	done = EnumColorProfilesA(NULL, &wanted, names, &size, &count);
	note("profiles %d %d", done, count > 0);
	BOOL found = FALSE;
	for (const char *at = (const char *)names; done && *at; at += lstrlenA(at) + 1)
		found = found || !lstrcmpiA(at, again);
	note(" %d\n", found);
	SetLastError(0);
	done = EnumColorProfilesA("machine", &wanted, names, &size, &count);
	note("profiles elsewhere %d", done);
	note(" %lu", GetLastError());
	note("\n");
	SetLastError(0);
	done = EnumColorProfilesA(NULL, &wanted, names, NULL, &count);
	note("profiles without a size %d", done);
	note(" %lu", GetLastError());
	note("\n");
	SetLastError(0);
	done = InstallColorProfileA(NULL, NULL);
	note("install nothing %d", done);
	note(" %lu", GetLastError());
	note("\n");
	SetLastError(0);
	done = InstallColorProfileA(NULL, "C:\\nothing.icm");
	note("install missing %d", done);
	note(" %lu", GetLastError());
	note("\n");
	SetLastError(0);
	done = UninstallColorProfileA(NULL, NULL, FALSE);
	note("uninstall nothing %d", done);
	note(" %lu", GetLastError());
	note("\n");
}

/* ---- counters a program provides ---- */

static ULONG WINAPI asked(ULONG code, void *buffer, ULONG size)
{
	return ERROR_SUCCESS;
}

static void show_provider(void)
{
	ULONG (WINAPI *start)(GUID *, PERFLIBREQUEST, HANDLE *) = entry("advapi32.dll", "PerfStartProvider");
	ULONG (WINAPI *stop)(HANDLE) = entry("advapi32.dll", "PerfStopProvider");
	ULONG (WINAPI *describe)(HANDLE, PERF_COUNTERSET_INFO *, ULONG) = entry("advapi32.dll", "PerfSetCounterSetInfo");
	PERF_COUNTERSET_INSTANCE *(WINAPI *create)(HANDLE, const GUID *, const WCHAR *, ULONG) = entry("advapi32.dll", "PerfCreateInstance");
	ULONG (WINAPI *drop)(HANDLE, PERF_COUNTERSET_INSTANCE *) = entry("advapi32.dll", "PerfDeleteInstance");
	PERF_COUNTERSET_INSTANCE *(WINAPI *query)(HANDLE, const GUID *, const WCHAR *, ULONG) = entry("advapi32.dll", "PerfQueryInstance");
	ULONG (WINAPI *set)(HANDLE, PERF_COUNTERSET_INSTANCE *, ULONG, ULONG) = entry("advapi32.dll", "PerfSetULongCounterValue");
	ULONG (WINAPI *add)(HANDLE, PERF_COUNTERSET_INSTANCE *, ULONG, ULONG) = entry("advapi32.dll", "PerfIncrementULongCounterValue");
	ULONG (WINAPI *take)(HANDLE, PERF_COUNTERSET_INSTANCE *, ULONG, ULONG) = entry("advapi32.dll", "PerfDecrementULongCounterValue");
	ULONG (WINAPI *set_long)(HANDLE, PERF_COUNTERSET_INSTANCE *, ULONG, ULONGLONG) = entry("advapi32.dll", "PerfSetULongLongCounterValue");
	ULONG (WINAPI *add_long)(HANDLE, PERF_COUNTERSET_INSTANCE *, ULONG, ULONGLONG) = entry("advapi32.dll", "PerfIncrementULongLongCounterValue");
	ULONG (WINAPI *refer)(HANDLE, PERF_COUNTERSET_INSTANCE *, ULONG, void *) = entry("advapi32.dll", "PerfSetCounterRefValue");
	struct {
		PERF_COUNTERSET_INFO set;
		PERF_COUNTER_INFO counters[4];
	} about = {{second_set, own_provider, 4, PERF_COUNTERSET_MULTI_INSTANCES},
		{{1, PERF_COUNTER_COUNTER, 0, 4}, {2, PERF_COUNTER_BULK_COUNT, 0, 8}, {5, PERF_COUNTER_COUNTER, PERF_ATTRIB_BY_REFERENCE, 4}, {7, PERF_COUNTER_RAWCOUNT, 0, 4}}};
	HANDLE provider = NULL, again = NULL;
	ULONG error, value = 9;
	about.set.CounterSetGuid = first_set;
	if (!start || !create)
		return;
	error = start(NULL, asked, &provider);
	note("start without a name %lu\n", error);
	error = start((GUID *)&own_provider, asked, NULL);
	note("start nowhere %lu\n", error);
	error = start((GUID *)&own_provider, asked, &provider);
	note("start %lu\n", error);
	error = start((GUID *)&own_provider, NULL, &again);
	note("start again %lu %d\n", error, again != provider);
	error = stop(again);
	note("stop %lu\n", error);
	about.set.NumCounters = 0;
	error = describe(provider, &about.set, sizeof about.set);
	note("describe nothing %lu\n", error);
	about.set.NumCounters = 4;
	error = describe(provider, &about.set, sizeof about - 1);
	note("describe short %lu\n", error);
	about.set.InstanceType = 99;
	error = describe(provider, &about.set, sizeof about);
	note("describe strange %lu\n", error);
	about.set.InstanceType = PERF_COUNTERSET_MULTI_INSTANCES;
	error = describe(provider, &about.set, sizeof about);
	note("describe %lu\n", error);
	error = describe(provider, &about.set, sizeof about);
	note("describe again %lu\n", error);
	about.set.CounterSetGuid = second_set;
	about.set.InstanceType = PERF_COUNTERSET_SINGLE_INSTANCE;
	error = describe(provider, &about.set, sizeof about);
	note("describe single %lu\n", error);
	SetLastError(0);
	PERF_COUNTERSET_INSTANCE *made = create(provider, NULL, L"one", 1);
	note("create without a set %d", made != NULL);
	note(" %lu", GetLastError());
	note("\n");
	SetLastError(0);
	made = create(provider, &first_set, NULL, 1);
	note("create without a name %d", made != NULL);
	note(" %lu", GetLastError());
	note("\n");
	SetLastError(0);
	made = create(provider, &own_provider, L"one", 1);
	note("create in an unknown set %d", made != NULL);
	note(" %lu", GetLastError());
	note("\n");
	SetLastError(0);
	made = create(provider, &first_set, L"one", 1);
	note("create %d", made != NULL);
	note(" %lu", GetLastError());
	note("\n");
	if (!made)
		return;
	note("instance %lu", made->dwSize);
	note(" %lu %lu", made->InstanceId, made->InstanceNameOffset);
	note(" %lu\n", made->InstanceNameSize);
	SetLastError(0);
	PERF_COUNTERSET_INSTANCE *other = create(provider, &first_set, L"one", 1);
	note("create twice %d", other != NULL);
	note(" %lu", GetLastError());
	note("\n");
	SetLastError(0);
	other = create(provider, &first_set, L"one", 2);
	note("create with another number %d", other != NULL);
	note(" %lu", GetLastError());
	note("\n");
	SetLastError(0);
	other = create(provider, &second_set, L"one", 0);
	note("create the single one %d", other != NULL);
	note(" %lu", GetLastError());
	note("\n");
	other = query(provider, &first_set, L"one", 1);
	note("query %d\n", other == made);
	SetLastError(0);
	other = query(provider, &first_set, L"two", 1);
	note("query another %d", other != NULL);
	note(" %lu", GetLastError());
	note("\n");
	const ULONGLONG *values = (const ULONGLONG *)(made + 1);
	error = set(provider, made, 1, 40);
	note("set %lu", error);
	error = add(provider, made, 1, 5);
	note(" %lu", error);
	error = take(provider, made, 1, 2);
	note(" %lu: %lu\n", error, (DWORD)values[0]);
	error = set_long(provider, made, 2, 100);
	note("set long %lu", error);
	error = add_long(provider, made, 2, 11);
	note(" %lu: %lu\n", error, (DWORD)values[1]);
	error = set_long(provider, made, 1, 100);
	note("set the short one long %lu: %lu\n", error, (DWORD)values[0]);
	error = set(provider, made, 2, 100);
	note("set the long one short %lu: %lu\n", error, (DWORD)values[1]);
	error = set(provider, made, 3, 100);
	note("set an unknown one %lu\n", error);
	error = refer(provider, made, 5, &value);
	note("refer %lu %d\n", error, *(ULONG **)&values[2] == &value);
	error = refer(provider, made, 1, &value);
	note("refer another %lu\n", error);
	error = set(provider, made, 5, 100);
	note("set the referred one %lu\n", error);
	error = drop(provider, made);
	note("drop %lu\n", error);
	SetLastError(0);
	other = query(provider, &first_set, L"one", 1);
	note("query the dropped one %d", other != NULL);
	note(" %lu", GetLastError());
	note("\n");
	error = stop(provider);
	note("stop %lu\n", error);
}

/* ---- counters for Visual Basic ---- */

static void show_counters(void)
{
	double (WINAPI *value_of)(HANDLE, LONG *) = entry("pdh.dll", "PdhVbGetDoubleCounterValue");
	PDH_HQUERY query;
	PDH_HCOUNTER counter;
	LONG status;
	PdhOpenQueryA(NULL, 0, &query);
	PdhAddCounterA(query, "\\System\\System Up Time", 0, &counter);
	if (value_of) {
		double value = value_of(counter, &status);
		note("value before %08lx", status);
		note(" %d\n", (int)(value * 10));
		PdhCollectQueryData(query);
		value = value_of(counter, &status);
		note("value after %08lx", status);
		note(" %d\n", value > 0);
		value = value_of(NULL, &status);
		note("value of nothing %08lx", status);
		note(" %d\n", (int)(value * 10));
	}
	static BYTE about[4096];
	DWORD size = 0;
	status = PdhGetCounterInfoA(counter, FALSE, &size, (PDH_COUNTER_INFO_A *)about);
	note("about without room %08lx %d\n", status, size > sizeof(PDH_COUNTER_INFO_A));
	const DWORD needed = size;
	size = sizeof(PDH_COUNTER_INFO_A);
	status = PdhGetCounterInfoA(counter, FALSE, &size, (PDH_COUNTER_INFO_A *)about);
	note("about small %08lx %d\n", status, size == needed);
	size = needed;
	status = PdhGetCounterInfoA(counter, FALSE, &size, (PDH_COUNTER_INFO_A *)about);
	const PDH_COUNTER_INFO_A *info = (const PDH_COUNTER_INFO_A *)about;
	note("about %08lx", status);
	note(" %lx", info->dwType);
	note(" %ld %ld", info->lScale, info->lDefaultScale);
	note(" '%s'\n", info->szCounterName);
	status = PdhGetCounterInfoA(counter, FALSE, NULL, NULL);
	note("about without a size %08lx\n", status);
	status = PdhGetCounterInfoA(NULL, FALSE, &size, NULL);
	note("about nothing %08lx\n", status);
	PdhCloseQuery(query);
}

/* ---- names of services ---- */

static void show_names(void)
{
	DWORD (WINAPI *make)(LPCWSTR, LPCWSTR, DWORD *, LPWSTR) = entry("ntdsapi.dll", "DsClientMakeSpnForTargetServerW");
	static const WCHAR *const pairs[][2] = {{L"http", L"host.example.com"}, {NULL, L"host"}, {L"http", NULL}, {L"", L"host"}, {L"cifs", L"10.0.0.1"}};
	if (!make)
		return;
	for (int at = 0; at < ARRAYSIZE(pairs); ++at) {
		WCHAR out[80] = L"-";
		char narrow[80];
		DWORD size = ARRAYSIZE(out), error = make(pairs[at][0], pairs[at][1], &size, out);
		WideCharToMultiByte(CP_ACP, 0, out, -1, narrow, sizeof narrow, NULL, NULL);
		note("name %d: %lu", at, error);
		note(" %lu '%s'\n", size, narrow);
	}
	DWORD size = 0, error = make(L"http", L"host", &size, NULL);
	note("name without room: %lu %lu\n", error, size);
}

void raven_entry(void)
{
#ifndef SHOW_LINES
	measured_sums = answers;
	measured_count = ARRAYSIZE(answers);
#endif
	OleInitialize(NULL);
	show_blocks();
	show_records();
	show_disk();
	show_atoms();
	show_drawing();
	show_verbs();
	show_web_names();
	show_profiles();
	show_names();
	show_provider();
	show_counters();
#if defined(__i386__) && !defined(SHOW_LINES)
	/* 32-bit programs have OpenGL only from a library given to them, so these last lines are left out. */
	measured_line = measured_count;
	(void)show_scaled;
#else
	show_scaled();
#endif
	measured_end();
}
