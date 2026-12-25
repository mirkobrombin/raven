/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 *
 * The atl.dll of Windows as a program built with ATL 3 uses it: a module with its objects, classes of windows, and the properties of a
 * control kept in a stream and in a bag. */
#define COBJMACROS
#include <windows.h>
#include <ole2.h>
#include <ocidl.h>
#include <oaidl.h>
#include "measured_lines.h"
#include "atl_answers.inc"

typedef UINT_PTR word;
static BOOL quiet;
static HMODULE library;
#define FIND(name) ((void *)GetProcAddress(library, name))

/* ---- the structures of ATL 3 ---- */

typedef struct {
	const CLSID *clsid;
	HRESULT (WINAPI *update)(BOOL);
	HRESULT (WINAPI *factory)(void *, REFIID, void **);
	HRESULT (WINAPI *create)(void *, REFIID, void **);
	IUnknown *made;
	DWORD registered;
	const WCHAR *(WINAPI *description)(void);
	const void *(WINAPI *categories)(void);
	void (WINAPI *whole)(BOOL);
} object_entry;

typedef struct {
	UINT size;
	HINSTANCE instance, resources, types;
	object_entry *objects;
	LONG locks;
	HANDLE heap;
	CRITICAL_SECTION one, two, three;
	DWORD build;
	void *windows;
	BOOL destroy;
	GUID *version;
	DWORD mask;
	HANDLE *heaps;
	int count;
	void *terms;
} module_data;

typedef struct { void *object; DWORD thread; void *next; } window_data;
typedef struct {
	WNDCLASSEXW about;
	const WCHAR *base;
	WNDPROC under;
	const WCHAR *cursor;
	BOOL system_cursor;
	ATOM atom;
	WCHAR name[5 + 2 * sizeof(void *)];
} window_class;
typedef struct { const WCHAR *name; DISPID id; const CLSID *page; const IID *face; DWORD_PTR offset; DWORD size; VARTYPE type; } property_entry;
typedef struct { const IID *iid; DWORD_PTR data; void *function; } interface_entry;

static const CLSID one = {0x51f0c0a1, 0x1111, 0x4222, {1, 2, 3, 4, 5, 6, 7, 1}}, two = {0x51f0c0a2, 0x1111, 0x4222, {1, 2, 3, 4, 5, 6, 7, 2}};
static const GUID nothing;

/* ---- an object ---- */

static HRESULT WINAPI simple_query(IUnknown *self, REFIID iid, void **out)
{
	*out = IsEqualGUID(iid, &IID_IUnknown) || IsEqualGUID(iid, &IID_IClassFactory) ? self : NULL;
	return *out ? S_OK : E_NOINTERFACE;
}
static ULONG WINAPI simple_reference(IUnknown *self) { return (void)self, 2; }
static ULONG WINAPI simple_release(IUnknown *self) { return (void)self, quiet ? (void)0 : note("released\n"), 1; }
static IUnknownVtbl simple_table = {simple_query, simple_reference, simple_release};
static IUnknown simple = {&simple_table};

static HRESULT WINAPI update_one(BOOL on) { return note("update one %d\n", on), S_OK; }
static HRESULT WINAPI update_two(BOOL on) { return note("update two %d\n", on), on ? E_ACCESSDENIED : S_OK; }
static HRESULT WINAPI make_factory(void *create, REFIID iid, void **out) { return note("factory %d\n", create != NULL), simple_query(&simple, iid, out); }
static HRESULT WINAPI make(void *outer, REFIID iid, void **out) { return simple_query(outer, iid, out); }
static const WCHAR *WINAPI described(void) { return L"One that is only there inside"; }
static const WCHAR *WINAPI plain(void) { return NULL; }
static const void *WINAPI no_categories(void) { return NULL; }
static void WINAPI whole(BOOL starts) { note("whole %d\n", starts); }
static void WINAPI ends(DWORD_PTR value) { note("ends %d\n", (int)value); }

static object_entry objects[] = {
	{&one, update_one, make_factory, make, NULL, 0, plain, no_categories, whole},
	{&two, update_two, make_factory, make, NULL, 0, described, no_categories, whole},
	{NULL},
};

static void modules(void)
{
	static module_data module;
	HRESULT (WINAPI *const init)(void *, void *, HINSTANCE) = FIND("AtlModuleInit");
	HRESULT (WINAPI *const term)(void *) = FIND("AtlModuleTerm");
	HRESULT (WINAPI *const object)(void *, REFCLSID, REFIID, void **) = FIND("AtlModuleGetClassObject");
	HRESULT (WINAPI *const enroll)(void *, DWORD, DWORD) = FIND("AtlModuleRegisterClassObjects");
	HRESULT (WINAPI *const revoke)(void *) = FIND("AtlModuleRevokeClassObjects");
	HRESULT (WINAPI *const setup)(void *, BOOL, const CLSID *) = FIND("AtlModuleRegisterServer");
	HRESULT (WINAPI *const remove)(void *, const CLSID *) = FIND("AtlModuleUnregisterServer");
	HRESULT (WINAPI *const after)(void *, void *, DWORD_PTR) = FIND("AtlModuleAddTermFunc");
	void (WINAPI *const add)(void *, void *, void *) = FIND("AtlModuleAddCreateWndData");
	void *(WINAPI *const extract)(void *) = FIND("AtlModuleExtractCreateWndData");
	DWORD (WINAPI *const version)(void *) = FIND("AtlGetVersion");
	window_data first, second;
	IUnknown *out = (IUnknown *)5;
	note("version %x\n", version(NULL));
	note("nothing %x", init(NULL, NULL, NULL));
	module.size = 20;
	note(" small %x\n", init(&module, objects, GetModuleHandleW(NULL)));
	module.size = sizeof module;
	module.locks = 9;
	note("init %x\n", init(&module, objects, GetModuleHandleW(NULL)));
	note("locks %d heap %d windows %d destroy %d build %x terms %d\n", module.locks, module.heap != NULL, module.windows != NULL, module.destroy & 1, module.build, module.terms != NULL);
	note("get %x\n", object(&module, &one, &IID_IUnknown, (void **)&out));
	note("made %d\n", out == &simple);
	note("again %x\n", object(&module, &one, &IID_IDispatch, (void **)&out));
	note("null %d other %x\n", out == NULL, object(&module, &nothing, &IID_IUnknown, (void **)&out));
	note("nowhere %x none %x\n", object(&module, &one, &IID_IUnknown, NULL), object(NULL, &one, &IID_IUnknown, (void **)&out));
	/* How often COM itself holds a class object is its own matter. */
	quiet = TRUE;
	note("enroll %x\n", enroll(&module, CLSCTX_LOCAL_SERVER, REGCLS_MULTIPLEUSE));
	note("cookies %d %d", objects[0].registered != 0, objects[1].registered != 0);
	note(" revoke %x\n", revoke(&module));
	quiet = FALSE;
	note("setup %x\n", setup(&module, FALSE, NULL));
	note("setup of two %x\n", setup(&module, FALSE, &two));
	note("remove %x none %x\n", remove(&module, NULL), remove(NULL, NULL));
	add(&module, &first, (void *)1);
	add(&module, &second, (void *)2);
	note("data %d", (int)(word)extract(&module));
	note(" %d", (int)(word)extract(&module));
	note(" %d thread %d\n", (int)(word)extract(&module), first.thread == GetCurrentThreadId());
	note("after %x", after(&module, ends, 1));
	note(" %x\n", after(&module, ends, 2));
	note("term %x none %x\n", term(&module), term(NULL));
	note("left %d %d\n", objects[0].made != NULL, module.terms != NULL);
	/* The structure of ATL 2, which ends before the build. */
	module.size = FIELD_OFFSET(module_data, build);
	note("older %x\n", init(&module, NULL, GetModuleHandleW(NULL)));
	note("objects %x\n", object(&module, &one, &IID_IUnknown, (void **)&out));
	note("term %x\n", term(&module));
}

static LRESULT WINAPI procedure(HWND window, UINT message, WPARAM wide, LPARAM lengthy) { return DefWindowProcW(window, message, wide, lengthy); }

static void windows(void)
{
	static module_data module = {sizeof module};
	static window_class own = {{sizeof(WNDCLASSEXW), CS_HREDRAW | CS_GLOBALCLASS, procedure, 0, 0, NULL, NULL, NULL, NULL, NULL, L"Raven own class"}, NULL, NULL, (WCHAR *)IDC_ARROW, TRUE};
	static window_class unnamed = {{sizeof(WNDCLASSEXW), 0, procedure}, NULL, NULL, (WCHAR *)IDC_ARROW, TRUE};
	static window_class over = {{sizeof(WNDCLASSEXW), 0, procedure, 0, 0, NULL, NULL, NULL, NULL, NULL, L"Raven over a button"}, L"Button"};
	static window_class lost = {{sizeof(WNDCLASSEXW), 0, procedure, 0, 0, NULL, NULL, NULL, NULL, NULL, L"Raven over nothing"}, L"No such class"};
	ATOM (WINAPI *const enroll)(void *, window_class *, WNDPROC *) = FIND("AtlModuleRegisterWndClassInfoW");
	HRESULT (WINAPI *const init)(void *, void *, HINSTANCE) = FIND("AtlModuleInit");
	HRESULT (WINAPI *const term)(void *) = FIND("AtlModuleTerm");
	WNDCLASSEXW found = {sizeof found};
	WNDPROC under = (WNDPROC)7;
	ATOM atom;
	init(&module, NULL, GetModuleHandleW(NULL));
	atom = enroll(&module, &own, &under);
	note("own %d same %d", atom != 0, atom == own.atom);
	note(" under %d style %x cursor %d", under == (WNDPROC)7, own.about.style, own.about.hCursor == LoadCursorW(NULL, (WCHAR *)IDC_ARROW));
	note(" again %d there %d\n", enroll(&module, &own, &under) == atom, GetClassInfoExW(GetModuleHandleW(NULL), L"Raven own class", &found) == atom);
	atom = enroll(&module, &unnamed, &under);
	note("unnamed %d [%c%c%c%c] %d named %d\n", atom != 0, unnamed.name[0], unnamed.name[1], unnamed.name[2], unnamed.name[3], lstrlenW(unnamed.name), unnamed.about.lpszClassName == unnamed.name);
	atom = enroll(&module, &over, &under);
	GetClassInfoExW(NULL, L"Button", &found);
	note("over %d under %d", atom != 0, under == over.under && under != (WNDPROC)7);
	note(" extra %d own %d [%S]\n", over.about.cbWndExtra == found.cbWndExtra, over.about.lpfnWndProc == procedure, over.about.lpszClassName);
	under = (WNDPROC)7;
	note("lost %d under %d\n", enroll(&module, &lost, &under), under == (WNDPROC)7);
	term(&module);
	UnregisterClassW(L"Raven own class", GetModuleHandleW(NULL));
	UnregisterClassW(L"Raven over a button", GetModuleHandleW(NULL));
	UnregisterClassW(unnamed.name, GetModuleHandleW(NULL));
}

/* ---- a control ---- */

typedef struct {
	IDispatch face;
	LONG number;
	short small;
	BYTE tiny;
} control;
static VARIANT kept[3];

static HRESULT WINAPI control_query(IDispatch *self, REFIID iid, void **out)
{
	*out = IsEqualGUID(iid, &IID_IUnknown) || IsEqualGUID(iid, &IID_IDispatch) ? self : NULL;
	return *out ? S_OK : E_NOINTERFACE;
}
static ULONG WINAPI control_reference(IDispatch *self) { return (void)self, 2; }
static HRESULT WINAPI control_count(IDispatch *self, UINT *count) { return (void)self, *count = 0, S_OK; }
static HRESULT WINAPI control_info(IDispatch *self, UINT index, LCID locale, ITypeInfo **out) { return (void)self, (void)index, (void)locale, (void)out, E_NOTIMPL; }
static HRESULT WINAPI control_names(IDispatch *self, REFIID iid, LPOLESTR *names, UINT count, LCID locale, DISPID *ids)
{
	return (void)self, (void)iid, (void)names, (void)count, (void)locale, (void)ids, E_NOTIMPL;
}
static HRESULT WINAPI control_invoke(IDispatch *self, DISPID id, REFIID iid, LCID locale, WORD flags, DISPPARAMS *given, VARIANT *out, EXCEPINFO *info, UINT *bad)
{
	(void)self, (void)iid, (void)locale, (void)info, (void)bad;
	note("invoke %d flags %x arguments %d named %d", (int)id, flags, given->cArgs, given->cNamedArgs);
	if (given->cArgs)
		note(" type %d", V_VT(given->rgvarg));
	note("\n");
	if (id < 1 || id > 3)
		return DISP_E_MEMBERNOTFOUND;
	if (flags & DISPATCH_PROPERTYGET)
		return VariantCopy(out, kept + id - 1);
	return VariantCopy(kept + id - 1, given->rgvarg);
}
static IDispatchVtbl control_table = {control_query, control_reference, control_reference, control_count, control_info, control_names, control_invoke};
static control shown = {{&control_table}, 0x01020304, 0x0506, 7};

static const property_entry properties[] = {
	{L"Number", 0, &nothing, NULL, FIELD_OFFSET(control, number), 4, VT_I4}, {L"Small", 0, &nothing, NULL, FIELD_OFFSET(control, small), 2, VT_I2},
	{L"Caption", 1, &nothing, &IID_IDispatch, 0, 0, VT_EMPTY}, {L"Ratio", 2, &nothing, &IID_IDispatch, 0, 0, VT_EMPTY}, {L"Shown", 3, &nothing, &IID_IDispatch, 0, 0, VT_EMPTY}, {NULL}};

/* A bag that answers with what it is told to hold. */
static HRESULT WINAPI bag_query(IPropertyBag *self, REFIID iid, void **out) { return (void)iid, *out = self, S_OK; }
static ULONG WINAPI bag_reference(IPropertyBag *self) { return (void)self, 2; }
static HRESULT WINAPI bag_read(IPropertyBag *self, LPCOLESTR name, VARIANT *value, IErrorLog *log)
{
	(void)self, (void)log;
	note("read [%S] as %d\n", name, V_VT(value));
	if (name[0] == 'S' && name[1] == 'h')
		return E_INVALIDARG;
	if (V_VT(value) == VT_I4)
		return V_I4(value) = 34, S_OK;
	if (V_VT(value) == VT_I2)
		return V_I2(value) = 12, S_OK;
	VariantClear(value);
	V_VT(value) = VT_BSTR;
	V_BSTR(value) = SysAllocString(name[0] == 'C' ? L"From the bag" : L"12");
	return S_OK;
}
static HRESULT WINAPI bag_write(IPropertyBag *self, LPCOLESTR name, VARIANT *value)
{
	(void)self;
	note("write [%S] of %d", name, V_VT(value));
	return V_VT(value) == VT_BSTR ? note(" [%S]\n", V_BSTR(value)) : note(" %d\n", V_VT(value) == VT_I4 ? V_I4(value) : V_VT(value) == VT_I2 ? V_I2(value) : -1), S_OK;
}
static IPropertyBagVtbl bag_table = {bag_query, bag_reference, bag_reference, bag_read, bag_write};
static IPropertyBag bag = {&bag_table};

static void persistence(void)
{
	HRESULT (WINAPI *const save)(IStream *, BOOL, const void *, void *, IUnknown *) = FIND("AtlIPersistStreamInit_Save");
	HRESULT (WINAPI *const load)(IStream *, const void *, void *, IUnknown *) = FIND("AtlIPersistStreamInit_Load");
	HRESULT (WINAPI *const put)(IPropertyBag *, BOOL, BOOL, const void *, void *, IUnknown *) = FIND("AtlIPersistPropertyBag_Save");
	HRESULT (WINAPI *const get)(IPropertyBag *, IErrorLog *, const void *, void *, IUnknown *) = FIND("AtlIPersistPropertyBag_Load");
	IUnknown *const self = (IUnknown *)&shown.face;
	LARGE_INTEGER start = {0};
	IStream *stream;
	HGLOBAL block;
	STATSTG about;
	V_VT(kept) = VT_BSTR, V_BSTR(kept) = SysAllocString(L"Hi");
	V_VT(kept + 1) = VT_R8, V_R8(kept + 1) = 1.5;
	V_VT(kept + 2) = VT_BOOL, V_BOOL(kept + 2) = VARIANT_TRUE;
	CreateStreamOnHGlobal(NULL, TRUE, &stream);
	note("save %x\n", save(stream, TRUE, properties, &shown, self));
	GetHGlobalFromStream(stream, &block);
	IStream_Stat(stream, &about, STATFLAG_NONAME);
	const BYTE *const bytes = GlobalLock(block);
	note("%d bytes:", about.cbSize.LowPart);
	for (UINT index = 0; index < about.cbSize.LowPart; ++index)
		note(" %02x", bytes[index]);
	note("\n");
	GlobalUnlock(block);
	IStream_Seek(stream, start, STREAM_SEEK_SET, NULL);
	shown.number = 0, shown.small = 0;
	for (UINT index = 0; index < 3; ++index)
		VariantClear(kept + index);
	note("load %x\n", load(stream, properties, &shown, self));
	note("%x %x %d [%S] %d %d\n", shown.number, shown.small, V_VT(kept), V_VT(kept) == VT_BSTR ? V_BSTR(kept) : L"", V_VT(kept + 1), V_VT(kept + 2));
	note("past the end %x\n", load(stream, properties, &shown, self));
	note("no control %x no map %x\n", save(stream, TRUE, properties, &shown, NULL), save(stream, TRUE, NULL, &shown, self));
	IStream_Release(stream);
	note("put %x\n", put(&bag, TRUE, TRUE, properties, &shown, self));
	note("get %x\n", get(&bag, NULL, properties, &shown, self));
	note("%d %d %d %d %d\n", shown.number, shown.small, V_VT(kept), V_VT(kept + 1), V_VT(kept + 2));
}

static HRESULT WINAPI chained(void *self, REFIID iid, void **out, DWORD_PTR data)
{
	(void)self, (void)iid, (void)out;
	note("chained %d\n", (int)data);
	return data == 8 ? E_ACCESSDENIED : E_NOINTERFACE;
}

static void others(void)
{
	static const interface_entry faces[] = {{&IID_IDispatch, 0, (void *)1}, {NULL, 7, chained}, {&IID_IStream, 8, chained}, {&IID_IStorage, 9, chained}, {NULL, 0, NULL}};
	HRESULT (WINAPI *const ask)(void *, const void *, REFIID, void **) = FIND("AtlInternalQueryInterface");
	HRESULT (WINAPI *const error)(REFCLSID, const WCHAR *, DWORD, const WCHAR *, REFIID, HRESULT, HINSTANCE) = FIND("AtlSetErrorInfo");
	DEVMODEA *(WINAPI *const narrow)(DEVMODEA *, const DEVMODEW *) = FIND("AtlDevModeW2A");
	void *out = (void *)5;
	note("unknown %x\n", ask(&shown, faces, &IID_IUnknown, &out));
	note("same %d dispatch %x\n", out == &shown, ask(&shown, faces, &IID_IDispatch, &out));
	note("stream %x\n", ask(&shown, faces, &IID_IStream, &out));
	note("null %d storage %x\n", out == NULL, ask(&shown, faces, &IID_IStorage, &out));
	note("moniker %x nowhere %x\n", ask(&shown, faces, &IID_IMoniker, &out), ask(&shown, faces, &IID_IUnknown, NULL));

	IErrorInfo *info = NULL;
	BSTR text = NULL;
	DWORD help = 0;
	GUID from;
	note("error %x", error(&one, L"It went wrong", 12, L"C:\\help.hlp", &IID_IDispatch, 0, NULL));
	note(" kept %x", GetErrorInfo(0, &info));
	if (info) {
		IErrorInfo_GetDescription(info, &text);
		note(" [%S]", text ? text : L"none");
		IErrorInfo_GetHelpContext(info, &help);
		IErrorInfo_GetGUID(info, &from);
		note(" %d %d", help, IsEqualGUID(&from, &IID_IDispatch));
		IErrorInfo_GetSource(info, &text);
		note(" [%S]", text ? text : L"none");
		IErrorInfo_Release(info);
	}
	note(" given %x number %x\n", error(&one, L"No", 0, NULL, &IID_IDispatch, E_ACCESSDENIED, NULL), error(&one, (WCHAR *)77, 0, NULL, &IID_IDispatch, 0, GetModuleHandleW(NULL)));

	static struct { DEVMODEW mode; BYTE extra[4]; } printer = {{L"A printer", 1, 2, sizeof(DEVMODEW), 4, DM_ORIENTATION}, {9, 8, 7, 6}};
	static struct { DEVMODEA mode; BYTE extra[4]; } made;
	printer.mode.dmOrientation = DMORIENT_LANDSCAPE;
	lstrcpyW(printer.mode.dmFormName, L"A4");
	printer.mode.dmPelsWidth = 1234;
	note("mode %d", narrow(&made.mode, &printer.mode) == &made.mode);
	note(" [%s] [%s] %d %d %d", (char *)made.mode.dmDeviceName, (char *)made.mode.dmFormName, made.mode.dmSize == sizeof(DEVMODEA), made.mode.dmDriverExtra, made.mode.dmOrientation);
	note(" %d extra %d %d\n", made.mode.dmPelsWidth, made.extra[0], made.extra[3]);
}

int raven_entry(void)
{
	CoInitialize(NULL);
	library = LoadLibraryW(L"atl.dll");
#ifndef SHOW_LINES
	measured_sums = answers;
	measured_count = ARRAYSIZE(answers);
#endif
	note("library %d\n", library != NULL);
	modules();
	windows();
	persistence();
	others();
	measured_end();
	return 0;
}
