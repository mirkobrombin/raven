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

static void show_stream(void)
{
	HRESULT status = CreateStreamOnHGlobal(NULL, TRUE, &memory);
	ULONG done = 7;
	note("stream %08lx\n", status);
	status = IStream_Write(memory, "Hello World!", 12, &done);
	note("write %08lx %lu\n", status, done);
	move(0, 0, STREAM_SEEK_CUR);
	move(0, 123, 3);
	move(0, 0, STREAM_SEEK_SET);
	move(0, 0, STREAM_SEEK_END);
	move(0, (DWORD)-4, STREAM_SEEK_END);
	move(~0u, (DWORD)-4, STREAM_SEEK_CUR);
	move(~0u, 3, STREAM_SEEK_SET);
	move(5, 3, STREAM_SEEK_SET);
	move(0, 0x80000000, STREAM_SEEK_CUR);
	move(0, 0x80000000, STREAM_SEEK_SET);
	move(0, 0x7fffffff, STREAM_SEEK_SET);
	move(0, 9, STREAM_SEEK_CUR);
	move(0, 0x7fffffff, STREAM_SEEK_CUR);
	move(0, (DWORD)-9, STREAM_SEEK_CUR);
	move(0, 0x7fffffff, STREAM_SEEK_END);
	move(0, 12, STREAM_SEEK_SET);
	move(0, (DWORD)-13, STREAM_SEEK_CUR);
	resize(~0u, 0);
	resize(1, 20);
	resize(0, 8);
	resize(0, 0);
	IStream_Release(memory);
}

/* ---- storages ---- */

static WCHAR file[MAX_PATH];

static IStorage *open(DWORD mode, HRESULT *status)
{
	IStorage *made = NULL;
	*status = StgOpenStorage(file, NULL, mode, NULL, 0, &made);
	return made;
}

static void show_opening(DWORD mode)
{
	static const DWORD seconds[] = {STGM_SHARE_EXCLUSIVE, STGM_SHARE_DENY_WRITE, STGM_SHARE_DENY_NONE | STGM_TRANSACTED, STGM_PRIORITY};
	static const DWORD streams[] = {STGM_SHARE_EXCLUSIVE, STGM_SHARE_EXCLUSIVE | STGM_WRITE, STGM_SHARE_EXCLUSIVE | STGM_READWRITE, STGM_SHARE_DENY_WRITE};
	HRESULT status;
	IStorage *const first = open(mode, &status);
	note("open %08lx: %08lx", mode, status);
	if (!first) {
		note("\n");
		return;
	}
	for (int at = 0; at < ARRAYSIZE(seconds); ++at) {
		IStorage *const second = open(seconds[at], &status);
		note(" %08lx", status);
		if (second)
			IStorage_Release(second);
	}
	note(", streams");
	for (int at = 0; at < ARRAYSIZE(streams); ++at) {
		IStream *stream = NULL;
		status = IStorage_OpenStream(first, L"inside", NULL, streams[at], 0, &stream);
		note(" %08lx", status);
		if (stream)
			IStream_Release(stream);
	}
	IStream *made = NULL;
	status = IStorage_CreateStream(first, L"new", STGM_CREATE | STGM_READWRITE | STGM_SHARE_EXCLUSIVE, 0, 0, &made);
	note(" %08lx", status);
	if (made)
		IStream_Release(made);
	note(", left %lu\n", IStorage_Release(first));
}

static void show_storages(void)
{
	static const DWORD shares[] = {0, STGM_SHARE_EXCLUSIVE, STGM_SHARE_DENY_WRITE, STGM_SHARE_DENY_READ, STGM_SHARE_DENY_NONE};
	static const DWORD kinds[] = {0, STGM_TRANSACTED, STGM_PRIORITY, STGM_TRANSACTED | STGM_NOSCRATCH, STGM_TRANSACTED | STGM_NOSNAPSHOT, STGM_DIRECT_SWMR};
	WCHAR folder[MAX_PATH];
	IStorage *made;
	IStream *stream;
	GetTempPathW(ARRAYSIZE(folder), folder);
	GetTempFileNameW(folder, L"ole", 0, file);
	HRESULT status = StgCreateDocfile(file, STGM_CREATE | STGM_SHARE_EXCLUSIVE | STGM_READWRITE, 0, &made);
	note("file %08lx\n", status);
	status = IStorage_CreateStream(made, L"inside", STGM_CREATE | STGM_READWRITE | STGM_SHARE_EXCLUSIVE, 0, 0, &stream);
	note("stream %08lx\n", status);
	IStream_Write(stream, "abc", 3, NULL);
	IStream_Release(stream);
	IStorage_Release(made);
	for (int kind = 0; kind < ARRAYSIZE(kinds); ++kind)
		for (int share = 0; share < ARRAYSIZE(shares); ++share)
			for (DWORD access = STGM_READ; access <= STGM_READWRITE; ++access)
				show_opening(kinds[kind] | shares[share] | access);
}

/* ---- property sets ---- */

static void show_name(const FMTID *id)
{
	WCHAR name[40] = {0};
	char text[40];
	FMTID back;
	HRESULT status = FmtIdToPropStgName(id, name);
	WideCharToMultiByte(CP_ACP, 0, name + 1, -1, text, sizeof text, NULL, NULL);
	note("name %08lx %d %s", status, *name, text);
	status = PropStgNameToFmtId(name, &back);
	note(" %08lx", status);
	note(" %d", IsEqualGUID(id, &back));
	CharUpperW(name + 1);
	status = PropStgNameToFmtId(name, &back);
	note(" %08lx", status);
	note(" %d", IsEqualGUID(id, &back));
	CharLowerW(name + 1);
	status = PropStgNameToFmtId(name, &back);
	note(" %08lx", status);
	note(" %d", IsEqualGUID(id, &back));
	note("\n");
}

static void show_write(IPropertyStorage *set, PROPID id, VARTYPE type, LONG number)
{
	PROPSPEC which = {PRSPEC_PROPID, {id}};
	PROPVARIANT value;
	PropVariantInit(&value);
	value.vt = type;
	value.lVal = number;
	HRESULT status = IPropertyStorage_WriteMultiple(set, 1, &which, &value, 0);
	note("write %08lx of kind %d as %ld:", id, type, number);
	note(" %08lx", status);
	status = IPropertyStorage_ReadMultiple(set, 1, &which, &value);
	note(" %08lx %d", status, value.vt);
	note(" %ld\n", value.vt == VT_I2 ? value.iVal : value.lVal);
}

static void show_sets(void)
{
	static const FMTID *const ids[] = {&FMTID_SummaryInformation, &FMTID_UserDefinedProperties, &FMTID_DocSummaryInformation, &set_name};
	IStorage *made = NULL;
	IPropertySetStorage *sets = NULL;
	IPropertyStorage *set;
	IEnumSTATPROPSETSTG *all;
	STATPROPSETSTG about;
	ULONG count;
	FMTID id;
	WCHAR name[40];
	HRESULT status = PropStgNameToFmtId(NULL, &id);
	note("nothing %08lx", status);
	status = PropStgNameToFmtId(L"\005SummaryInformation", NULL);
	note(" %08lx", status);
	status = PropStgNameToFmtId(L"\005short", &id);
	note(" %08lx", status);
	status = PropStgNameToFmtId(L"SummaryInformation", &id);
	note(" %08lx", status);
	status = FmtIdToPropStgName(NULL, name);
	note(" %08lx\n", status);
	show_name(&IID_IPropertySetStorage);
	show_name(&some_class);
	show_name(&set_name);
	show_name(&wide_name);
	show_name(&FMTID_SummaryInformation);
	status = StgCreateDocfile(NULL, STGM_CREATE | STGM_SHARE_EXCLUSIVE | STGM_READWRITE | STGM_DELETEONRELEASE, 0, &made);
	note("storage %08lx\n", status);
	status = StgCreatePropSetStg(made, 0, &sets);
	note("sets %08lx\n", status);
	for (int at = 0; at < ARRAYSIZE(ids); ++at) {
		set = NULL;
		status = IPropertySetStorage_Create(sets, ids[at], NULL, PROPSETFLAG_ANSI, STGM_CREATE | STGM_READWRITE | STGM_SHARE_EXCLUSIVE, &set);
		note("set %d %08lx\n", at, status);
		if (!set)
			continue;
		if (!at) {
			show_write(set, PID_DICTIONARY, VT_I4, 1);
			show_write(set, PID_BEHAVIOR, VT_I4, 1);
			show_write(set, PID_BEHAVIOR, VT_UI4, 1);
			show_write(set, PID_BEHAVIOR, VT_UI4, 2);
			show_write(set, PID_LOCALE, VT_I4, 1033);
			show_write(set, PID_LOCALE, VT_UI4, 1040);
			show_write(set, PID_CODEPAGE, VT_I2, 1200);
			show_write(set, PID_SECURITY, VT_I4, 1);
			show_write(set, PID_MODIFY_TIME, VT_I4, 1);
		}
		show_write(set, 0x10, VT_I4, 10 + at);
		note("left %lu\n", IPropertyStorage_Release(set));
	}
	for (int at = 0; at < ARRAYSIZE(ids); ++at)
		for (int mode = 0; mode < 4; ++mode) {
			static const DWORD modes[] = {STGM_READ, STGM_READWRITE, STGM_READWRITE | STGM_TRANSACTED, STGM_WRITE};
			PROPSPEC which = {PRSPEC_PROPID, {0x10}};
			PROPVARIANT value;
			PropVariantInit(&value);
			set = NULL;
			status = IPropertySetStorage_Open(sets, ids[at], modes[mode] | STGM_SHARE_EXCLUSIVE, &set);
			note("open %d %08lx: %08lx", at, modes[mode], status);
			if (set) {
				status = IPropertyStorage_ReadMultiple(set, 1, &which, &value);
				note(" %08lx %d", status, value.vt);
				note(" %ld", value.lVal);
				IPropertyStorage_Release(set);
			}
			note("\n");
		}
	status = IPropertySetStorage_Enum(sets, &all);
	note("all %08lx\n", status);
	for (int at = 0; at < 5; ++at) {
		status = IEnumSTATPROPSETSTG_Next(all, 1, &about, &count);
		note("next %08lx %lu", status, count);
		int found = -1;
		for (int one = 0; status == S_OK && one < ARRAYSIZE(ids); ++one)
			if (IsEqualGUID(&about.fmtid, ids[one]))
				found = one;
		note(" %d\n", found >= 0);
	}
	IEnumSTATPROPSETSTG_Reset(all);
	for (ULONG by = 0; by < 6; by += 2) {
		status = IEnumSTATPROPSETSTG_Skip(all, by);
		note("skip %lu %08lx\n", by, status);
	}
	IEnumSTATPROPSETSTG_Release(all);
	/* The sets of a document, each made when the other is there. */
	for (int at = 0; at < 3; ++at) {
		static const DWORD create[] = {0, 0, STGM_CREATE};
		const FMTID *const id_of = at ? &FMTID_UserDefinedProperties : &FMTID_DocSummaryInformation;
		if (at < 2)
			IPropertySetStorage_Delete(sets, &FMTID_UserDefinedProperties);
		if (!at)
			IPropertySetStorage_Delete(sets, &FMTID_DocSummaryInformation);
		set = NULL;
		status = IPropertySetStorage_Create(sets, id_of, NULL, PROPSETFLAG_ANSI, create[at] | STGM_READWRITE | STGM_SHARE_EXCLUSIVE, &set);
		note("document %d %08lx", at, status);
		if (set)
			IPropertyStorage_Release(set);
		for (int one = 1; one < 3; ++one) {
			set = NULL;
			status = IPropertySetStorage_Open(sets, ids[one], STGM_READ | STGM_SHARE_EXCLUSIVE, &set);
			note(" %08lx", status);
			if (set)
				IPropertyStorage_Release(set);
		}
		note("\n");
	}
	IPropertySetStorage_Release(sets);
	IStorage_Release(made);
}

/* ---- names of objects ---- */

static void show_moniker(IBindCtx *context, const WCHAR *name)
{
	IMoniker *made = (IMoniker *)1;
	ULONG eaten = 0xdeadbeef;
	DWORD kind = 77;
	WCHAR *back = NULL;
	const HRESULT status = MkParseDisplayName(context, name, &eaten, &made);
	note("name %S:", name);
	note(" %08lx %lu", status, eaten);
	if (SUCCEEDED(status) && made) {
		IMoniker_IsSystemMoniker(made, &kind);
		IMoniker_GetDisplayName(made, context, NULL, &back);
		note(" %lu %S", kind, back ? back : L"none");
		CoTaskMemFree(back);
		IMoniker_Release(made);
	} else {
		note(" %d", (int)(made == NULL));
	}
	note("\n");
}

static void show_monikers(void)
{
	static const WCHAR *const names[] = {
		L"clsid:11111111-0000-0000-2222-444444444444", L"clsid:11111111-0000-0000-2222-444444444444:", L"CLSID:{11111111-0000-0000-2222-444444444444}:",
		L"clsid:11111111-0000-0000-2222-444444444444;extra data:", L"clsid:11111111-0000-0000-2222-444444444444;extra data",
		L"clsid:11111111-0000-0000-2222-444444444444;different;more:rest", L"clsid:11111111-0000-0000-2222-444444444444rest", L"clsid:",
		L"new:11111111-0000-0000-2222-444444444444", L"new:{11111111-0000-0000-2222-444444444444};extra:", L"no.such.name:thing", L"@no.such.name", L"C:\\no such file",
	};
	IBindCtx *context;
	CreateBindCtx(0, &context);
	for (int at = 0; at < 16; ++at) {
		ULONG eaten = 0xdeadbeef;
		IMoniker *made = (IMoniker *)0xbeef;
		const HRESULT status = MkParseDisplayName(at & 8 ? context : NULL, at & 4 ? L"" : NULL, at & 2 ? &eaten : NULL, at & 1 ? &made : NULL);
		note("parse %d: %08lx %d", at, status, eaten == 0xdeadbeef);
		note(" %d\n", made == (IMoniker *)0xbeef);
	}
	for (int at = 0; at < ARRAYSIZE(names); ++at)
		show_moniker(context, names[at]);
	IBindCtx_Release(context);
}

/* ---- where things are dropped ---- */

static LONG held;
static HRESULT WINAPI target_query(IDropTarget *self, REFIID iid, void **out)
{
	*out = IsEqualGUID(iid, &IID_IUnknown) || IsEqualGUID(iid, &IID_IDropTarget) ? self : NULL;
	if (*out)
		++held;
	return *out ? S_OK : E_NOINTERFACE;
}
static ULONG WINAPI target_add(IDropTarget *self) { return ++held; }
static ULONG WINAPI target_release(IDropTarget *self) { return --held; }
static HRESULT WINAPI target_enter(IDropTarget *self, IDataObject *data, DWORD keys, POINTL at, DWORD *effect) { return S_OK; }
static HRESULT WINAPI target_over(IDropTarget *self, DWORD keys, POINTL at, DWORD *effect) { return S_OK; }
static HRESULT WINAPI target_leave(IDropTarget *self) { return S_OK; }
static IDropTargetVtbl target_calls = {target_query, target_add, target_release, target_enter, target_over, target_leave, target_enter};
static IDropTarget target = {&target_calls};

static void show_dropping(void)
{
	const HWND window = CreateWindowExW(0, L"STATIC", NULL, WS_POPUP, 0, 0, 10, 10, NULL, NULL, NULL, NULL);
	const HWND gone = CreateWindowExW(0, L"STATIC", NULL, WS_POPUP, 0, 0, 10, 10, NULL, NULL, NULL, NULL);
	HRESULT status = RegisterDragDrop(window, &target);
	note("drop without OLE %08lx %ld\n", status, held);
	status = OleInitialize(NULL);
	note("OLE %08lx\n", status);
	status = RegisterDragDrop(window, NULL);
	note("drop on nothing %08lx\n", status);
	status = RegisterDragDrop(NULL, &target);
	note("drop nowhere %08lx\n", status);
	status = RegisterDragDrop(window, &target);
	note("drop %08lx %d", status, held > 0);
	note(" %d\n", GetPropW(window, L"OleDropTargetInterface") == (HANDLE)&target);
	status = RegisterDragDrop(window, &target);
	note("drop again %08lx\n", status);
	status = RegisterDragDrop(gone, &target);
	DestroyWindow(gone);
	const HRESULT after = RevokeDragDrop(gone);
	note("drop on what goes %08lx %08lx\n", status, after);
	OleUninitialize();
	note("without OLE %d", held > 0);
	status = RevokeDragDrop(window);
	note(" %08lx", status);
	status = RevokeDragDrop(NULL);
	note(" %08lx\n", status);
	DestroyWindow(window);
}

/* ---- handles written for another place ---- */

typedef ULONG (__RPC_USER *size_call)(ULONG *, ULONG, void *);
typedef BYTE *(__RPC_USER *write_call)(ULONG *, BYTE *, void *);

static void show_handle(const char *name, void *handle, ULONG own, HMODULE library)
{
	char call[64];
	ULONG room[256];
	wsprintfA(call, "%s_UserSize", name);
	const size_call size = (size_call)GetProcAddress(library, call);
	wsprintfA(call, "%s_UserMarshal", name);
	const write_call write = (write_call)GetProcAddress(library, call);
	if (!size || !write) {
		note("%s missing\n", name);
		return;
	}
	/* A window or a device context means nothing on another machine: Windows raises an error there. */
	const BOOL local = !lstrcmpA(name, "HWND") || !lstrcmpA(name, "HDC");
	for (ULONG context = 0; context < 4; ++context) {
		if (local && context == MSHCTX_DIFFERENTMACHINE)
			continue;
		USER_MARSHAL_CB about;
		MIDL_STUB_MESSAGE stub;
		RPC_MESSAGE message;
		BYTE *const bytes = (BYTE *)room;
		memset(&about, 0, sizeof about);
		memset(&stub, 0, sizeof stub);
		memset(&message, 0, sizeof message);
		memset(room, 0xcc, sizeof room);
		message.DataRepresentation = NDR_LOCAL_DATA_REPRESENTATION;
		stub.RpcMsg = &message;
		stub.IsClient = TRUE;
		about.Flags = MAKELONG(context, NDR_LOCAL_DATA_REPRESENTATION);
		about.pStubMsg = &stub;
		about.Signature = USER_MARSHAL_CB_SIGNATURE;
		about.CBType = USER_MARSHAL_CB_BUFFER_SIZE;
		const ULONG needed = size(&about.Flags, 1, handle);
		message.Buffer = stub.Buffer = stub.BufferStart = bytes;
		message.BufferLength = stub.BufferLength = sizeof room;
		stub.BufferEnd = bytes + sizeof room;
		about.CBType = USER_MARSHAL_CB_MARSHALL;
		const BYTE *const end = write(&about.Flags, bytes + 1, handle);
		const int length = (int)(end - bytes);
		note("%s for %lu: %d", name, context, length);
		note(" %d", needed >= (ULONG)length);
		for (int at = 1; at < (length + 3) / 4 && at < 24; ++at)
			if (own && room[at] == own)
				note(" own");
			else if (sizeof(void *) == 8 && own && !room[at] && at > 1 && room[at - 1] == own)
				note(" high");
			else
				note(" %lx", room[at]);
		note("\n");
	}
}

static void show_handles(void)
{
	const HMODULE library = GetModuleHandleW(L"ole32.dll");
	HWND window = GetDesktopWindow();
	CLIPFORMAT text = CF_TEXT, own = RegisterClipboardFormatW(L"MyFormat");
	HGLOBAL none = NULL, data = GlobalAlloc(GMEM_FIXED, 16);
	HDC screen = GetDC(NULL);
	HBITMAP picture = CreateBitmap(4, 2, 1, 1, "\1\0\2");
	memset(data, 0x5a, 16);
	show_handle("CLIPFORMAT", &text, 0, library);
	show_handle("CLIPFORMAT", &own, own, library);
	show_handle("HWND", &window, (ULONG)(ULONG_PTR)window, library);
	show_handle("HDC", &screen, (ULONG)(ULONG_PTR)screen, library);
	show_handle("HGLOBAL", &none, 0, library);
	show_handle("HGLOBAL", &data, (ULONG)(ULONG_PTR)data, library);
	show_handle("HBITMAP", &none, 0, library);
	show_handle("HBITMAP", &picture, (ULONG)(ULONG_PTR)picture, library);
	show_handle("HMETAFILEPICT", &none, 0, library);
	show_handle("HENHMETAFILE", &none, 0, library);
	show_handle("HMETAFILE", &none, 0, library);
	show_handle("HPALETTE", &none, 0, library);
	static const struct {
		WORD version, count;
		PALETTEENTRY entries[2];
	} colours = {0x300, 2, {{1, 2, 3, 0}, {4, 5, 6, 0}}};
	HPALETTE palette = CreatePalette((const LOGPALETTE *)&colours);
	HDC recorder = CreateMetaFileW(NULL);
	HMETAFILE records = CloseMetaFile(recorder);
	const RECT frame = {0, 0, 100, 100};
	recorder = CreateEnhMetaFileW(NULL, NULL, &frame, NULL);
	HENHMETAFILE enhanced = CloseEnhMetaFile(recorder);
	HGLOBAL placed = GlobalAlloc(GMEM_MOVEABLE, sizeof(METAFILEPICT));
	METAFILEPICT *const place = GlobalLock(placed);
	place->mm = MM_ANISOTROPIC;
	place->xExt = 100;
	place->yExt = 200;
	place->hMF = records;
	GlobalUnlock(placed);
	show_handle("HPALETTE", &palette, (ULONG)(ULONG_PTR)palette, library);
	show_handle("HMETAFILE", &records, (ULONG)(ULONG_PTR)records, library);
	show_handle("HMETAFILEPICT", &placed, (ULONG)(ULONG_PTR)placed, library);
	show_handle("HENHMETAFILE", &enhanced, (ULONG)(ULONG_PTR)enhanced, library);
	GlobalFree(placed);
	DeleteMetaFile(records);
	DeleteEnhMetaFile(enhanced);
	DeleteObject(palette);
	ReleaseDC(NULL, screen);
	DeleteObject(picture);
	GlobalFree(data);
}

/* ---- caches ---- */

static BOOL CALLBACK go_on(ULONG_PTR wanted) { return (BOOL)wanted; }

static void show_cache(void)
{
	IOleCache2 *cache;
	IViewObject *view;
	IPersistStorage *stored;
	IStorage *storage;
	DWORD cookie, frozen;
	HRESULT status = CreateDataCache(NULL, &GUID_NULL, &IID_IOleCache2, (void **)&cache);
	note("cache %08lx\n", status);
	IOleCache2_QueryInterface(cache, &IID_IViewObject, (void **)&view);
	IOleCache2_QueryInterface(cache, &IID_IPersistStorage, (void **)&stored);
	status = StgCreateDocfile(NULL, STGM_CREATE | STGM_SHARE_EXCLUSIVE | STGM_READWRITE | STGM_DELETEONRELEASE, 0, &storage);
	status = IPersistStorage_InitNew(stored, storage);
	note("new %08lx\n", status);
	for (CLIPFORMAT format = 0; format <= CF_DIBV5; ++format) {
		note("format %d:", format);
		for (int medium = 0; medium < 8; ++medium) {
			FORMATETC asked = {format, NULL, DVASPECT_THUMBNAIL, -1, medium ? 1u << (medium - 1) : 0};
			status = IOleCache2_Cache(cache, &asked, 0, &cookie);
			note(" %lx", status);
			if (SUCCEEDED(status) && cookie)
				IOleCache2_Uncache(cache, cookie);
		}
		note("\n");
	}
	FORMATETC picture = {CF_METAFILEPICT, NULL, DVASPECT_ICON, -1, TYMED_MFPICT}, blank = {0, NULL, DVASPECT_ICON, -1, TYMED_MFPICT};
	status = IOleCache2_Cache(cache, &blank, 0, &cookie);
	note("icon %08lx\n", status);
	status = IOleCache2_Cache(cache, &blank, 0, &cookie);
	note("icon again %08lx\n", status);
	status = IOleCache2_Cache(cache, &picture, 0, &cookie);
	note("icon as picture %08lx\n", status);
	STGMEDIUM medium = {TYMED_MFPICT};
	medium.hMetaFilePict = OleMetafilePictFromIconAndLabel(LoadIconW(NULL, (const WCHAR *)IDI_APPLICATION), (WCHAR *)L"name", (WCHAR *)L"file.exe", 0);
	note("picture %d\n", medium.hMetaFilePict != NULL);
	picture.dwAspect = DVASPECT_CONTENT;
	status = IOleCache2_SetData(cache, &picture, &medium, FALSE);
	note("data of another aspect %08lx\n", status);
	picture.dwAspect = DVASPECT_ICON;
	status = IOleCache2_SetData(cache, &picture, &medium, FALSE);
	note("data %08lx\n", status);
	ReleaseStgMedium(&medium);
	const HDC canvas = CreateCompatibleDC(NULL);
	const RECTL place = {0, 0, 100, 100};
	for (DWORD aspect = 1; aspect <= 8; aspect *= 2) {
		status = IViewObject_Draw(view, aspect, -1, NULL, NULL, NULL, canvas, &place, NULL, NULL, 0);
		note("draw %lu %08lx", aspect, status);
		status = IViewObject_Draw(view, aspect, -1, NULL, NULL, NULL, canvas, &place, NULL, go_on, 1);
		note(" %08lx", status);
		status = IViewObject_Draw(view, aspect, -1, NULL, NULL, NULL, canvas, &place, NULL, go_on, 0);
		note(" %08lx", status);
		frozen = 0;
		status = IViewObject_Freeze(view, aspect, -1, NULL, &frozen);
		note(", freeze %08lx %d", status, frozen != 0);
		const DWORD first = frozen;
		status = IViewObject_Freeze(view, aspect, -1, NULL, &frozen);
		note(" %08lx %d", status, first && frozen == first);
		status = IViewObject_Unfreeze(view, first);
		note(" %08lx\n", status);
	}
	status = IViewObject_Unfreeze(view, 0xdead);
	note("unfreeze %08lx\n", status);
	DeleteDC(canvas);
	status = IOleCache2_InitCache(cache, NULL);
	note("fill from nothing %08lx\n", status);
	status = IPersistStorage_Save(stored, storage, TRUE);
	note("save %08lx", status);
	status = IPersistStorage_SaveCompleted(stored, NULL);
	note(" %08lx", status);
	status = IPersistStorage_IsDirty(stored);
	note(" %08lx\n", status);
	IPersistStorage_Release(stored);
	IViewObject_Release(view);
	note("left %lu\n", IOleCache2_Release(cache));
	IStorage_Release(storage);
}

/* ---- the handler of a class nobody has ---- */

static void show_handler(void)
{
	IOleObject *object = NULL;
	IPersistStorage *stored;
	IStorage *storage;
	IStream *stream = NULL;
	ULONG words[16] = {0}, size = 0;
	CLSID kind;
	HRESULT status = OleCreateDefaultHandler(&some_class, NULL, &IID_IOleObject, (void **)&object);
	note("handler %08lx\n", status);
	status = StgCreateDocfile(NULL, STGM_CREATE | STGM_SHARE_EXCLUSIVE | STGM_READWRITE | STGM_DELETEONRELEASE, 0, &storage);
	IOleObject_QueryInterface(object, &IID_IPersistStorage, (void **)&stored);
	status = IPersistStorage_InitNew(stored, storage);
	note("new %08lx\n", status);
	status = IStorage_OpenStream(storage, L"\001Ole", NULL, STGM_READ | STGM_SHARE_EXCLUSIVE, 0, &stream);
	note("stream %08lx\n", status);
	if (stream) {
		IStream_Read(stream, words, sizeof words, &size);
		note("holds %lu:", size);
		for (ULONG at = 0; at < size / 4; ++at)
			note(" %lx", words[at]);
		note("\n");
		IStream_Release(stream);
	}
	status = IPersistStorage_GetClassID(stored, &kind);
	note("class %08lx", status);
	note(" %d", IsEqualGUID(&kind, &some_class));
	note(" %lx", kind.Data1);
	note("\n");
	status = IPersistStorage_IsDirty(stored);
	note("changed %08lx\n", status);
	IPersistStorage_Release(stored);
	IOleObject_Release(object);
	IStorage_Release(storage);
}

static void show_classes(void)
{
	IUnknown *made = NULL;
	WCHAR *name = NULL;
	CLSID id;
	HRESULT status = CoGetClassObject(&free_marshaler, CLSCTX_INPROC_SERVER, NULL, &IID_IUnknown, (void **)&made);
	note("marshaler %08lx\n", status);
	if (made)
		IUnknown_Release(made);
	status = ProgIDFromCLSID(&font_class, &name);
	note("font %08lx %S\n", status, name ? name : L"none");
	CoTaskMemFree(name);
	status = ProgIDFromCLSID(&picture_class, &name);
	note("picture %08lx %S\n", status, name ? name : L"none");
	CoTaskMemFree(name);
	status = CLSIDFromProgID(L"StdFont", &id);
	note("font %08lx", status);
	note(" %d", IsEqualGUID(&id, &font_class));
	note("\n");
	status = CLSIDFromString(L"StdPicture", &id);
	note("picture %08lx", status);
	note(" %d", IsEqualGUID(&id, &picture_class));
	note("\n");
	status = CLSIDFromProgID(L"no.such", &id);
	note("nobody %08lx", status);
	note(" %d", IsEqualGUID(&id, &GUID_NULL));
	note("\n");
	status = CLSIDFromString(L"{11111111-0000-0000-2222-44444444444}", &id);
	note("broken %08lx", status);
	note(" %d", IsEqualGUID(&id, &GUID_NULL));
	note("\n");
}

void raven_entry(void)
{
#ifndef SHOW_LINES
	measured_sums = answers;
	measured_count = ARRAYSIZE(answers);
#endif
	show_without_com();
	show_dropping();
	CoInitialize(NULL);
	OleInitialize(NULL);
	show_classes();
	show_stream();
	show_storages();
	show_sets();
	show_monikers();
	show_handles();
	show_handler();
	show_cache();
	DeleteFileW(file);
	measured_end();
}
