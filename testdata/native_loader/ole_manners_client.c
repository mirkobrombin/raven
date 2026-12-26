/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 *
 * How the functions of ole32.dll take what is out of the ordinary: threads without COM, streams moved past their ends, storages opened in
 * every mode, the names of property sets, monikers of classes, handles written for another place, and what a data cache accepts. */
#define COBJMACROS
#define INITGUID
#include <windows.h>
#include <ole2.h>
#include <cguid.h>
#include <olectl.h>
#include <propidl.h>
#include "measured_lines.h"
#ifndef SHOW_LINES
#include "ole_manners_answers.inc"
#endif

DEFINE_GUID(font_class, 0x0be35203, 0x8f91, 0x11ce, 0x9d, 0xe3, 0x00, 0xaa, 0x00, 0x4b, 0xb8, 0x51);
DEFINE_GUID(picture_class, 0x0be35204, 0x8f91, 0x11ce, 0x9d, 0xe3, 0x00, 0xaa, 0x00, 0x4b, 0xb8, 0x51);
DEFINE_GUID(interface_table, 0x00000323, 0, 0, 0xc0, 0, 0, 0, 0, 0, 0, 0x46);
DEFINE_GUID(free_marshaler, 0x0000033a, 0, 0, 0xc0, 0, 0, 0, 0, 0, 0, 0x46);
DEFINE_GUID(some_class, 0x11111111, 0, 0, 0x22, 0x22, 0x44, 0x44, 0x44, 0x44, 0x44, 0x44);
DEFINE_GUID(set_name, 0x89abcdef, 0x4567, 0x0123, 0xfe, 0xdc, 0xba, 0x98, 0x76, 0x54, 0x32, 0x10);
DEFINE_GUID(wide_name, 0xffffffff, 0xffff, 0xffff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff);

/* ---- without COM ---- */

static void show_without_com(void)
{
	static const CLSID *const classes[] = {&font_class, &interface_table, &some_class};
	IUnknown *made;
	IStream *stream;
	ULONG_PTR token;
	APTTYPE kind;
	APTTYPEQUALIFIER more;
	HRESULT status;
	for (int at = 0; at < ARRAYSIZE(classes); ++at) {
		made = (IUnknown *)1;
		status = CoGetClassObject(classes[at], CLSCTX_INPROC_SERVER, NULL, &IID_IUnknown, (void **)&made);
		note("class %d: %08lx", at, status);
		note(" %d\n", (int)(made == NULL));
		made = (IUnknown *)1;
		status = CoCreateInstance(classes[at], NULL, CLSCTX_INPROC_SERVER, &IID_IUnknown, (void **)&made);
		note("instance %d: %08lx", at, status);
		note(" %d\n", (int)(made == NULL));
	}
	status = CoGetClassObject(&font_class, CLSCTX_INPROC_SERVER, NULL, &IID_IUnknown, NULL);
	note("class nowhere %08lx\n", status);
	status = CoGetApartmentType(&kind, &more);
	note("apartment %08lx\n", status);
	status = CoGetContextToken(&token);
	note("token %08lx\n", status);
	status = CreateStreamOnHGlobal(NULL, TRUE, &stream);
	note("stream %08lx\n", status);
	if (SUCCEEDED(status))
		IStream_Release(stream);
	status = CoRegisterMessageFilter(NULL, NULL);
	note("filter %08lx\n", status);
	status = DoDragDrop(NULL, NULL, 0, NULL);
	note("drag %08lx\n", status);
	status = OleSetClipboard(NULL);
	note("clipboard %08lx\n", status);
	status = OleFlushClipboard();
	note("flush %08lx\n", status);
}

/* ---- streams over memory ---- */

static IStream *memory;

static void move(DWORD high, DWORD low, DWORD origin)
{
	LARGE_INTEGER by;
	ULARGE_INTEGER at;
	by.HighPart = (LONG)high;
	by.LowPart = low;
	at.QuadPart = 0xcafecafecafecafe;
	const HRESULT status = IStream_Seek(memory, by, origin, &at);
	note("move %08lx.%08lx from %lu:", high, low, origin);
	note(" %08lx %08lx.%08lx\n", status, at.HighPart, at.LowPart);
}

static void resize(DWORD high, DWORD low)
{
	ULARGE_INTEGER size;
	STATSTG about;
	size.HighPart = high;
	size.LowPart = low;
	const HRESULT status = IStream_SetSize(memory, size);
	IStream_Stat(memory, &about, STATFLAG_NONAME);
	note("size %08lx.%08lx:", high, low);
	note(" %08lx %08lx.%08lx\n", status, about.cbSize.HighPart, about.cbSize.LowPart);
}
