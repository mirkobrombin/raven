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
