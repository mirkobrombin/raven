#define WIN32_LEAN_AND_MEAN
#include <windows.h>

/* Imported as programs import them, from the Windows Runtime's API set. */
__declspec(dllimport) HRESULT WINAPI RoInitialize(int type);
__declspec(dllimport) void WINAPI RoUninitialize(void);
__declspec(dllimport) HRESULT WINAPI RoGetActivationFactory(void *name, const GUID *iid, void **factory);
__declspec(dllimport) HRESULT WINAPI RoActivateInstance(void *name, void **instance);
__declspec(dllimport) void WINAPI CoTaskMemFree(void *block);
__declspec(dllimport) const WCHAR *WINAPI WindowsGetStringRawBuffer(void *string, UINT32 *length);
__declspec(dllimport) HRESULT WINAPI WindowsDeleteString(void *string);
/* shlwapi's table-driven QueryInterface, which Office's own objects answer through. */
typedef struct {
	const GUID *iid;
	DWORD offset;
} interface_entry;
__declspec(dllimport) HRESULT WINAPI QISearch(void *object, const interface_entry *table, const GUID *iid, void **out);

/* The string header programs built with C++/WinRT write themselves for a reference: flags, length, two unused words, the characters. */
struct reference {
	UINT32 flags, length, unused[2];
	const WCHAR *text;
};

/* An interface pointer seen as its table of methods; the first six are IInspectable's. */
typedef struct {
	void **table;
} object;

#define METHOD(self, index, type) ((type)(self)->table[index])

typedef ULONG (WINAPI *release_method)(object *);
typedef HRESULT (WINAPI *query_method)(object *, const GUID *, void **);
typedef HRESULT (WINAPI *flag_method)(object *, BYTE *);
typedef HRESULT (WINAPI *number_method)(object *, INT32 *);
typedef HRESULT (WINAPI *object_method)(object *, object **);
typedef HRESULT (WINAPI *string_method)(object *, void *, object **);
typedef HRESULT (WINAPI *handler_method)(object *, object *);
typedef HRESULT (WINAPI *event_method)(object *, object *, INT64 *);

static const GUID retail_info = {0x0712c6b8, 0x8b92, 0x4f2a, {0x84, 0x99, 0x03, 0x1f, 0x17, 0x98, 0xd6, 0xef}};
static const GUID shared_mode = {0x893df40e, 0xcad6, 0x4d50, {0x8c, 0x49, 0x6f, 0xcf, 0xc0, 0x3e, 0xdb, 0x29}};
static const GUID analytics_info = {0x1d5ee066, 0x188d, 0x5ba9, {0x43, 0x87, 0xac, 0xae, 0xb0, 0xe7, 0xe3, 0x05}};
static const GUID network_information = {0x5074f851, 0x950d, 0x4165, {0x9c, 0x15, 0x36, 0x56, 0x19, 0x48, 0x1e, 0xea}};
static const GUID connection_profile = {0x71ba143c, 0x598e, 0x49d0, {0x84, 0xeb, 0x8f, 0xeb, 0xae, 0xdc, 0xc1, 0x95}};
static const GUID profile_view = {0x6db1b492, 0x3852, 0x5df8, {0xa2, 0x9d, 0x69, 0x44, 0x00, 0x2f, 0x58, 0xd4}};
static const GUID profile_iterable = {0x34dabef9, 0x87d0, 0x5b1c, {0xa7, 0xac, 0x9d, 0x29, 0x0a, 0xde, 0xb0, 0xc8}};
static const GUID online_id = {0x85047792, 0xf634, 0x41e3, {0x96, 0xa4, 0x51, 0x64, 0xe9, 0x02, 0xc7, 0x40}};
static const GUID ticket_request_factory = {0xbebb0a08, 0x9e73, 0x4077, {0x96, 0x14, 0x08, 0x61, 0x4c, 0x0b, 0xc2, 0x45}};
static const GUID web_core = {0x6aca7c92, 0xa581, 0x4479, {0x9c, 0x10, 0x75, 0x2e, 0xff, 0x44, 0xfd, 0x34}};
static const GUID provider_operation = {0x88c66009, 0x12f7, 0x58e2, {0x8d, 0xbe, 0x6e, 0xfc, 0x62, 0x0c, 0x85, 0xba}};
static const GUID async_info = {0x00000036, 0x0000, 0x0000, {0xc0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x46}};
static const GUID core_application = {0x0aacf7a4, 0x5e1d, 0x49df, {0x80, 0x34, 0xfb, 0x6a, 0x68, 0xbc, 0x5e, 0xd1}};
static const GUID core_application2 = {0x998681fb, 0x1ab6, 0x4b7f, {0xbe, 0x4a, 0x9a, 0x06, 0x45, 0x22, 0x4c, 0x04}};
static const GUID language_factory = {0x9b0252ac, 0x0c27, 0x44f8, {0xb7, 0x92, 0x97, 0x93, 0xfb, 0x66, 0xc6, 0x3e}};
static const GUID language_statics = {0xb23cd557, 0x0865, 0x46d4, {0x89, 0xb8, 0xd5, 0x9b, 0xe8, 0x99, 0x0f, 0x0d}};
static const GUID app_languages_statics = {0x75b40847, 0x0a4c, 0x4a92, {0x95, 0x65, 0xfd, 0x63, 0xc9, 0x5f, 0x7a, 0xed}};
static const GUID property_set = {0x8a43ed9f, 0xf4e6, 0x4421, {0xac, 0xf9, 0x1d, 0xab, 0x29, 0x86, 0x82, 0x0c}};
static const GUID property_map = {0x1b0d3570, 0x0877, 0x5ec2, {0x8a, 0x2c, 0x3b, 0x95, 0x39, 0x50, 0x6a, 0xca}};
static const GUID api_information = {0x997439fe, 0xf681, 0x4a11, {0xb4, 0x16, 0xc1, 0x3a, 0x47, 0xe8, 0xba, 0x36}};
static const GUID property_iterable = {0xfe2f3d47, 0x5d47, 0x5499, {0x83, 0x74, 0x43, 0x0c, 0x7c, 0xda, 0x02, 0x04}};
/* The private face of CoreApplication through which the Windows App SDK hears of the last unhandled error of the process. */
static const GUID design_mode = {0x2c3893cc, 0xf81a, 0x4e7a, {0xb8, 0x57, 0x76, 0xa8, 0x08, 0x87, 0xe1, 0x85}};
static const GUID design_mode2 = {0x80cf8137, 0xb064, 0x4858, {0xbe, 0xc8, 0x3e, 0xba, 0x22, 0x35, 0x75, 0x35}};
static const GUID core_application_private = {0x17b0e613, 0x942a, 0x422d, {0x90, 0x4c, 0xf9, 0x0d, 0xc7, 0x1a, 0x7d, 0xae}};

static object *statics(const WCHAR *name, const GUID *iid)
{
	struct reference text = {1, (UINT32)lstrlenW(name), {0, 0}, name};
	object *out = NULL;
	return SUCCEEDED(RoGetActivationFactory(&text, iid, (void **)&out)) ? out : NULL;
}

/* A completion handler that records the status it was called with. */
static INT32 completion_status = -1;
static void *completed_operation;

static HRESULT WINAPI handler_query(object *self, const GUID *iid, void **out) { *out = self; return S_OK; }
static ULONG WINAPI handler_count(object *self) { return 1; }

static HRESULT WINAPI handler_invoke(object *self, void *operation, INT32 status)
{
	completed_operation = operation;
	completion_status = status;
	return S_OK;
}

static void *handler_table[] = {(void *)handler_query, (void *)handler_count, (void *)handler_count, (void *)handler_invoke};
static object handler = {handler_table};

/* A map change handler that records the kind of the last change. */
static INT32 last_change = -1;

static HRESULT WINAPI change_invoke(object *self, object *sender, object *args)
{
	return METHOD(args, 6, number_method)(args, &last_change);
}

static void *change_table[] = {(void *)handler_query, (void *)handler_count, (void *)handler_count, (void *)change_invoke};
static object change_handler = {change_table};

typedef HRESULT (WINAPI *lookup_method)(object *, void *, object **);
typedef HRESULT (WINAPI *has_key_method)(object *, void *, BYTE *);
typedef HRESULT (WINAPI *insert_method)(object *, void *, object *, BYTE *);
typedef HRESULT (WINAPI *remove_method)(object *, void *);

static const GUID media_device = {0xaa2d9a40, 0x909f, 0x4bba, {0xbf, 0x8b, 0x0c, 0x0d, 0x29, 0x6f, 0x14, 0xf0}};

static BOOL text_starts(void *text, const WCHAR *prefix, const WCHAR *suffix)
{
	UINT32 length = 0;
	const WCHAR *raw = WindowsGetStringRawBuffer(text, &length);
	const UINT32 head = (UINT32)lstrlenW(prefix), tail = (UINT32)lstrlenW(suffix);
	if (!raw || length < head + tail)
		return FALSE;
	for (UINT32 at = 0; at < head; ++at)
		if (raw[at] != prefix[at])
			return FALSE;
	return !lstrcmpiW(raw + length - tail, suffix);
}

struct media_event_worker {
	object handler;
	object *devices;
	HANDLE start;
	LONG refs;
};

static ULONG WINAPI media_handler_addref(object *self)
{
	return InterlockedIncrement(&((struct media_event_worker *)self)->refs);
}

static ULONG WINAPI media_handler_release(object *self)
{
	return InterlockedDecrement(&((struct media_event_worker *)self)->refs);
}

static HRESULT WINAPI media_handler_invoke(object *self, object *sender, object *args) { return E_UNEXPECTED; }

static void *media_handler_table[] = {(void *)handler_query, (void *)media_handler_addref, (void *)media_handler_release,
	(void *)media_handler_invoke};

/* Exercise both event lists from several apartments, keeping multiple subscriptions live at once. */
static DWORD WINAPI media_events(void *parameter)
{
	typedef HRESULT (WINAPI *remove_event)(object *, INT64);
	struct media_event_worker *self = parameter;
	if (FAILED(RoInitialize(0)))
		return 1;
	DWORD failure = 1;
	if (WaitForSingleObject(self->start, 5000) != WAIT_OBJECT_0)
		goto done;
	for (int round = 0; round < 16; ++round) {
		INT64 tokens[2][24];
		failure = 2;
		for (int index = 0; index < 24; ++index)
			for (int flow = 0; flow < 2; ++flow) {
				tokens[flow][index] = 0;
				if (METHOD(self->devices, 11 + flow * 2, event_method)(self->devices, &self->handler, &tokens[flow][index]) != S_OK ||
					!tokens[flow][index])
					goto done;
			}
		failure = 3;
		if (InterlockedCompareExchange(&self->refs, 0, 0) != 49)
			goto done;
		failure = 4;
		for (int index = 23; index >= 0; --index)
			for (int flow = 1; flow >= 0; --flow)
				if (METHOD(self->devices, 12 + flow * 2, remove_event)(self->devices, tokens[flow][index]) != S_OK)
					goto done;
		failure = 5;
		if (InterlockedCompareExchange(&self->refs, 0, 0) != 1)
			goto done;
	}
	failure = 0;
done:
	RoUninitialize();
	return failure;
}

static int check_media_events(object *devices)
{
	/* Keep the delegates alive even on a failed test: a lost registration may still hold one. */
	static struct media_event_worker workers[4];
	HANDLE threads[ARRAYSIZE(workers)], start = CreateEventW(NULL, TRUE, FALSE, NULL);
	if (!start)
		return 125;
	for (size_t index = 0; index < ARRAYSIZE(workers); ++index) {
		workers[index].handler.table = media_handler_table;
		workers[index].devices = devices;
		workers[index].start = start;
		workers[index].refs = 1;
		threads[index] = CreateThread(NULL, 0, media_events, &workers[index], 0, NULL);
		if (!threads[index])
			ExitProcess(125);
	}
	if (!SetEvent(start) || WaitForMultipleObjects(ARRAYSIZE(threads), threads, TRUE, 10000) != WAIT_OBJECT_0)
		ExitProcess(126);
	int failure = 0;
	for (size_t index = 0; index < ARRAYSIZE(threads); ++index) {
		DWORD status = 0;
		if (!GetExitCodeThread(threads[index], &status))
			failure = 127;
		else if (status && !failure)
			failure = 127 + (int)status;
		CloseHandle(threads[index]);
	}
	CloseHandle(start);
	return failure;
}

/* MediaDevice gives the device interface of each default audio endpoint and selectors by interface class. */
static int check_media_device(void)
{
	typedef HRESULT (WINAPI *text_method)(object *, void **);
	typedef HRESULT (WINAPI *role_method)(object *, INT32, void **);
	object *devices = statics(L"Windows.Media.Devices.MediaDevice", &media_device);
	void *text = NULL;
	if (!devices) return 120;
	if (METHOD(devices, 10, role_method)(devices, 0, &text) != S_OK ||
		!text_starts(text, L"\\\\?\\SWD#MMDEVAPI#{0.0.0.00000000}.", L"#{e6327cad-dcec-4949-ae8a-991e976a79d2}")) return 121;
	WindowsDeleteString(text);
	for (INT32 role = 0; role <= 1; ++role) {
		if (METHOD(devices, 9, role_method)(devices, role, &text) != S_OK ||
			!text_starts(text, L"\\\\?\\SWD#MMDEVAPI#{0.0.1.00000000}.", L"#{2eef81be-33fa-4800-9670-1cd474972c3f}")) return 122;
		WindowsDeleteString(text);
	}
	text = (void *)1;
	if (METHOD(devices, 10, role_method)(devices, 7, &text) != E_INVALIDARG || text) return 123;
	if (METHOD(devices, 7, text_method)(devices, &text) != S_OK ||
		!text_starts(text, L"System.Devices.InterfaceClassGuid:=\"{e6327cad", L"#True")) return 124;
	WindowsDeleteString(text);
	const int failure = check_media_events(devices);
	METHOD(devices, 2, release_method)(devices);
	return failure;
}

/* CoreApplication.Properties: one property set for the process, which keeps values, tells handlers of changes and iterates its pairs. */
static int check_properties(object *core)
{
	object *observable = NULL, *map = NULL, *iterable = NULL, *same = NULL;
	if (METHOD(core, 11, object_method)(core, &observable) != S_OK || !observable) return 32;
	if (METHOD(observable, 0, query_method)(observable, &property_set, (void **)&same) != S_OK) return 33;
	if (METHOD(observable, 0, query_method)(observable, &property_map, (void **)&map) != S_OK) return 34;
	if (METHOD(observable, 0, query_method)(observable, &property_iterable, (void **)&iterable) != S_OK) return 35;
	INT64 token = 0;
	if (METHOD(observable, 6, event_method)(observable, &change_handler, &token) != S_OK || !token) return 36;
	struct reference key = {1, 5, {0, 0}, L"Raven"};
	object *value = NULL;
	if (METHOD(map, 6, lookup_method)(map, &key, &value) != E_BOUNDS || value) return 37;
	BYTE replaced = 1;
	if (METHOD(map, 10, insert_method)(map, &key, &handler, &replaced) != S_OK || replaced || last_change != 1) return 38;
	if (METHOD(map, 10, insert_method)(map, &key, &handler, &replaced) != S_OK || !replaced || last_change != 3) return 39;
	if (METHOD(map, 6, lookup_method)(map, &key, &value) != S_OK || value != &handler) return 40;
	UINT32 size = 0;
	BYTE found = 0;
	if (METHOD(map, 7, number_method)(map, (INT32 *)&size) != S_OK || size != 1) return 41;
	if (METHOD(map, 8, has_key_method)(map, &key, &found) != S_OK || !found) return 42;
	object *iterator = NULL, *pair = NULL;
	if (METHOD(iterable, 6, object_method)(iterable, &iterator) != S_OK || !iterator) return 43;
	if (METHOD(iterator, 6, object_method)(iterator, &pair) != S_OK || !pair) return 44;
	if (METHOD(pair, 7, object_method)(pair, &value) != S_OK || value != &handler) return 45;
	object *view = NULL;
	if (METHOD(map, 9, object_method)(map, &view) != S_OK || !view) return 46;
	if (METHOD(map, 11, remove_method)(map, &key) != S_OK || last_change != 2) return 47;
	if (METHOD(map, 11, remove_method)(map, &key) != E_BOUNDS) return 48;
	size = 0;
	if (METHOD(view, 7, number_method)(view, (INT32 *)&size) != S_OK || size != 1) return 49;
	if (METHOD(observable, 7, HRESULT (WINAPI *)(object *, INT64))(observable, token) != S_OK) return 50;
	METHOD(view, 2, release_method)(view);
	METHOD(pair, 2, release_method)(pair);
	METHOD(iterator, 2, release_method)(iterator);
	return 0;
}

/* The system classes of the Windows Runtime as Office asks them while it starts: the device is no demonstration unit and no shared
 * device; the network is one wired profile whose connectivity matches the adapters; there is no web account provider, and the search
 * for one completes at once with nothing; a desktop process has no package identity but may take events and enable prelaunch, and keeps
 * properties for the whole process. */
/* An object with two interfaces, the second eight bytes in: QISearch finds each by its entry, IUnknown as the first, and nothing else. */
static const GUID first_face = {0x11111111, 0x2222, 0x3333, {0x44, 0x44, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55}};
static const GUID second_face = {0x66666666, 0x7777, 0x8888, {0x99, 0x99, 0xaa, 0xaa, 0xaa, 0xaa, 0xaa, 0xaa}};
static const GUID unknown_face = {0x00000000, 0x0000, 0x0000, {0xc0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x46}};

static int check_search(void)
{
	object faces[2] = {{handler_table}, {handler_table}};
	const interface_entry table[] = {{&first_face, 0}, {&second_face, sizeof(object)}, {NULL, 0}};
	void *out = (void *)1;
	if (QISearch(faces, table, &second_face, &out) != S_OK || out != &faces[1]) return 51;
	if (QISearch(faces, table, &unknown_face, &out) != S_OK || out != &faces[0]) return 52;
	if (QISearch(faces, table, &network_information, &out) != E_NOINTERFACE || out) return 53;
	return 0;
}

/* Whether a string a class answered holds the text; the string is freed. */
static BOOL holds(void *string, const WCHAR *text)
{
	UINT32 length = 0;
	const WCHAR *characters = WindowsGetStringRawBuffer(string, &length);
	const BOOL equal = CompareStringOrdinal(characters, (int)length, text, -1, FALSE) == CSTR_EQUAL;
	WindowsDeleteString(string);
	return equal;
}

/* AnalyticsInfo, which winget asks which Windows it runs on: the desktop family, at the version RtlGetVersion and the update build revision
 * give, packed in sixteen bits each and written in decimal, and the desktop form. */
/* What the CLR and programs built against newer SDKs ask before they touch a Windows Runtime type. */
static int check_metadata(void)
{
	typedef HRESULT (WINAPI *parse_function)(void *, DWORD *, void ***);
	object *api = statics(L"Windows.Foundation.Metadata.ApiInformation", &api_information);
	struct reference present = {1, 42, {0, 0}, L"Windows.Foundation.Metadata.ApiInformation"};
	struct reference absent = {1, 20, {0, 0}, L"Windows.Nothing.Here"};
	BYTE found = 0;
	if (!api) return 67;
	if (METHOD(api, 6, HRESULT (WINAPI *)(object *, void *, BYTE *))(api, &present, &found) != S_OK || !found) return 68;
	if (METHOD(api, 6, HRESULT (WINAPI *)(object *, void *, BYTE *))(api, &absent, &found) != S_OK || found) return 69;
	/* API contracts at the versions Windows 10 2004 to 22H2 have, as the SDK for 10.0.19041 lists them: WinUI 3 asks for version 7 or
	 * later of the universal one, newest first. */
	typedef HRESULT (WINAPI *major_method)(object *, void *, UINT16, BYTE *);
	typedef HRESULT (WINAPI *minor_method)(object *, void *, UINT16, UINT16, BYTE *);
	struct reference universal = {1, 39, {0, 0}, L"Windows.Foundation.UniversalApiContract"};
	struct reference foundation = {1, 37, {0, 0}, L"Windows.Foundation.FoundationContract"};
	if (METHOD(api, 14, major_method)(api, &universal, 10, &found) != S_OK || !found ||
		METHOD(api, 14, major_method)(api, &universal, 7, &found) != S_OK || !found) return 139;
	if (METHOD(api, 14, major_method)(api, &universal, 11, &found) != S_OK || found ||
		METHOD(api, 14, major_method)(api, &absent, 1, &found) != S_OK || found) return 140;
	if (METHOD(api, 15, minor_method)(api, &foundation, 4, 0, &found) != S_OK || !found ||
		METHOD(api, 15, minor_method)(api, &foundation, 4, 1, &found) != S_OK || found) return 141;

	/* WinUI 3 takes a handler for the final unhandled error there and gives it back by its token, or does not start. */
	object *core = statics(L"Windows.ApplicationModel.Core.CoreApplication", &core_application_private);
	INT64 token = 0;
	if (!core || METHOD(core, 11, HRESULT (WINAPI *)(object *, object *, INT64 *))(core, &handler, &token) != S_OK || !token) return 142;
	if (METHOD(core, 12, HRESULT (WINAPI *)(object *, INT64))(core, token) != S_OK) return 143;
	/* A program runs outside the designer: neither design mode is on. */
	object *designer = statics(L"Windows.ApplicationModel.DesignMode", &design_mode);
	if (!designer || METHOD(designer, 6, HRESULT (WINAPI *)(object *, BYTE *))(designer, &found) != S_OK || found) return 144;
	designer = statics(L"Windows.ApplicationModel.DesignMode", &design_mode2);
	found = 1;
	if (!designer || METHOD(designer, 6, HRESULT (WINAPI *)(object *, BYTE *))(designer, &found) != S_OK || found) return 145;

	HMODULE types = LoadLibraryW(L"WinTypes.dll");
	parse_function parse = types ? (parse_function)GetProcAddress(types, "RoParseTypeName") : NULL;
	if (!parse || !GetProcAddress(types, "RoResolveNamespace")) return 70;
	struct reference generic = {1, 68, {0, 0}, L"Windows.Foundation.Collections.IMap`2<String,Windows.Foundation.Uri>"};
	DWORD count = 0;
	void **parts = NULL;
	if (parse(&generic, &count, &parts) != S_OK || count != 3) return 71;
	UINT32 length = 0;
	const WCHAR *first = WindowsGetStringRawBuffer(parts[0], &length);
	if (length != 37 || CompareStringOrdinal(first, (int)length, L"Windows.Foundation.Collections.IMap`2", -1, FALSE) != CSTR_EQUAL) return 72;
	for (DWORD index = 0; index < count; ++index)
		WindowsDeleteString(parts[index]);
	CoTaskMemFree(parts);
	struct reference broken = {1, 8, {0, 0}, L"Broken<>"};
	if (parse(&broken, &count, &parts) != (HRESULT)0x80000010) return 73;

	WCHAR name[LOCALE_NAME_MAX_LENGTH];
	if (!LCIDToLocaleName(0x850, name, LOCALE_NAME_MAX_LENGTH, 0) || CompareStringOrdinal(name, -1, L"mn-Mong-CN", -1, FALSE) != CSTR_EQUAL)
		return 74;
	return LocaleNameToLCID(L"mn-Mong-CN", 0) == 0x850 ? 0 : 75;
}

static int check_analytics(void)
{
	object *analytics = statics(L"Windows.System.Profile.AnalyticsInfo", &analytics_info);
	if (!analytics) return 56;
	object *info = NULL;
	void *text = NULL;
	if (METHOD(analytics, 6, object_method)(analytics, &info) != S_OK || !info) return 57;
	if (METHOD(info, 6, object_method)(info, (object **)&text) != S_OK || !holds(text, L"Windows.Desktop")) return 58;
	LONG (WINAPI *get_version)(RTL_OSVERSIONINFOW *) =
		(LONG (WINAPI *)(RTL_OSVERSIONINFOW *))GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "RtlGetVersion");
	RTL_OSVERSIONINFOW version = {sizeof version};
	DWORD revision = 0, size = sizeof revision;
	if (!get_version || get_version(&version)) return 59;
	if (RegGetValueW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion", L"UBR", RRF_RT_REG_DWORD, NULL, &revision, &size))
		return 60;
	ULONGLONG packed = (ULONGLONG)version.dwMajorVersion << 48 | (ULONGLONG)version.dwMinorVersion << 32 |
		(ULONGLONG)version.dwBuildNumber << 16 | revision;
	WCHAR expected[21];
	int at = 20;
	expected[at] = 0;
	do {
		expected[--at] = (WCHAR)(L'0' + packed % 10);
		packed /= 10;
	} while (packed);
	if (METHOD(info, 7, object_method)(info, (object **)&text) != S_OK || !holds(text, expected + at)) return 61;
	METHOD(info, 2, release_method)(info);
	if (METHOD(analytics, 7, object_method)(analytics, (object **)&text) != S_OK || !holds(text, L"Desktop")) return 62;
	return 0;
}

/* Windows.Foundation.PropertyValue: a box reports its type and class name, answers IReference<T> of its own type and no other, and reads
 * as any numeric type that holds its value; a value that does not fit overflows, and a floating value or a string is not an integer. An
 * array box hands out a copy of its elements. */
static const GUID property_value_statics = {0x629bdbc8, 0xd932, 0x4ff4, {0x96, 0xb9, 0x8d, 0x96, 0xc5, 0xc1, 0xe8, 0x58}};
static const GUID property_value = {0x4bd682dd, 0x7554, 0x40e9, {0x9a, 0x9b, 0x82, 0x65, 0x4e, 0xde, 0x7e, 0x62}};
static const GUID reference_int32 = {0x548cefbd, 0xbc8a, 0x5fa0, {0x8d, 0xf2, 0x95, 0x74, 0x40, 0xfc, 0x8b, 0xf4}};
static const GUID reference_int64 = {0x4dda9e24, 0xe69f, 0x5c6a, {0xa0, 0xa6, 0x93, 0x42, 0x73, 0x65, 0xaf, 0x2a}};
static const GUID reference_array_int32 = {0xa6d080a5, 0xb087, 0x5bc2, {0x9a, 0x9f, 0x5c, 0xd6, 0x87, 0xb4, 0xd1, 0xf7}};

static int check_property_values(void)
{
	typedef HRESULT (WINAPI *int32_method)(object *, INT32, object **);
	typedef HRESULT (WINAPI *read_int32)(object *, INT32 *);
	object *statics_face = statics(L"Windows.Foundation.PropertyValue", &property_value_statics), *boxed = NULL, *other = NULL, *empty = (object *)1;
	if (!statics_face) return 100;
	if (METHOD(statics_face, 6, object_method)(statics_face, &empty) != S_OK || empty) return 101;
	if (METHOD(statics_face, 10, int32_method)(statics_face, -5, &boxed) != S_OK || !boxed) return 102;
	INT32 type = 0;
	BYTE numeric = 0;
	if (METHOD(boxed, 6, number_method)(boxed, &type) != S_OK || type != 4 || METHOD(boxed, 7, flag_method)(boxed, &numeric) != S_OK || !numeric)
		return 103;
	INT64 wide = 0;
	UINT32 unsigned_value = 7;
	double real = 0;
	if (METHOD(boxed, 13, HRESULT (WINAPI *)(object *, INT64 *))(boxed, &wide) != S_OK || wide != -5) return 104;
	if (METHOD(boxed, 12, HRESULT (WINAPI *)(object *, UINT32 *))(boxed, &unsigned_value) != (HRESULT)0x8002000a || unsigned_value != 7) return 105;
	if (METHOD(boxed, 16, HRESULT (WINAPI *)(object *, double *))(boxed, &real) != S_OK || real != -5.0) return 106;
	void *text = NULL;
	if (METHOD(boxed, 19, HRESULT (WINAPI *)(object *, void **))(boxed, &text) != (HRESULT)0x80020005) return 107;
	object *reference = NULL;
	INT32 held = 0;
	if (METHOD(boxed, 0, query_method)(boxed, &reference_int32, (void **)&reference) != S_OK ||
		METHOD(reference, 6, read_int32)(reference, &held) != S_OK || held != -5) return 108;
	METHOD(reference, 2, release_method)(reference);
	if (METHOD(boxed, 0, query_method)(boxed, &reference_int64, (void **)&other) != E_NOINTERFACE || other) return 109;
	void *name = NULL;
	if (METHOD(boxed, 4, HRESULT (WINAPI *)(object *, void **))(boxed, &name) != S_OK ||
		lstrcmpW(WindowsGetStringRawBuffer(name, NULL), L"Windows.Foundation.IReference`1<Int32>")) return 110;
	WindowsDeleteString(name);
	METHOD(boxed, 2, release_method)(boxed);

	/* 300 does not fit a byte; 1.5 is no integer, but reads as a float. */
	BYTE small = 0;
	FLOAT single = 0;
	if (METHOD(statics_face, 9, HRESULT (WINAPI *)(object *, UINT16, object **))(statics_face, 300, &boxed) != S_OK ||
		METHOD(boxed, 8, HRESULT (WINAPI *)(object *, BYTE *))(boxed, &small) != (HRESULT)0x8002000a) return 111;
	METHOD(boxed, 2, release_method)(boxed);
	if (METHOD(statics_face, 15, HRESULT (WINAPI *)(object *, double, object **))(statics_face, 1.5, &boxed) != S_OK ||
		METHOD(boxed, 11, read_int32)(boxed, &held) != (HRESULT)0x80020005 ||
		METHOD(boxed, 15, HRESULT (WINAPI *)(object *, FLOAT *))(boxed, &single) != S_OK || single != 1.5f) return 112;
	METHOD(boxed, 2, release_method)(boxed);

	/* A string box and a GUID box give back what they hold. */
	struct reference word = {1, 5, {0, 0}, L"Raven"};
	if (METHOD(statics_face, 18, string_method)(statics_face, &word, &boxed) != S_OK ||
		METHOD(boxed, 19, HRESULT (WINAPI *)(object *, void **))(boxed, &text) != S_OK ||
		lstrcmpW(WindowsGetStringRawBuffer(text, NULL), L"Raven")) return 113;
	WindowsDeleteString(text);
	METHOD(boxed, 2, release_method)(boxed);
	GUID guid = {0}, back = {0};
	guid.Data1 = 0x12345678;
	guid.Data4[7] = 9;
	if (METHOD(statics_face, 20, HRESULT (WINAPI *)(object *, GUID, object **))(statics_face, guid, &boxed) != S_OK ||
		METHOD(boxed, 20, HRESULT (WINAPI *)(object *, GUID *))(boxed, &back) != S_OK || !IsEqualGUID(&guid, &back)) return 114;
	METHOD(boxed, 2, release_method)(boxed);

	/* An array box: its type is the element's with 1024 added, and reading it, as the box or as IReferenceArray<Int32>, copies it. */
	const INT32 numbers[3] = {1, 2, 3};
	INT32 *copy = NULL;
	INT64 *wrong = NULL;
	UINT32 count = 0;
	if (METHOD(statics_face, 29, HRESULT (WINAPI *)(object *, UINT32, const INT32 *, object **))(statics_face, 3, numbers, &boxed) != S_OK ||
		METHOD(boxed, 6, number_method)(boxed, &type) != S_OK || type != 1028) return 115;
	if (METHOD(boxed, 29, HRESULT (WINAPI *)(object *, UINT32 *, INT32 **))(boxed, &count, &copy) != S_OK || count != 3 || !copy ||
		copy[0] != 1 || copy[2] != 3) return 116;
	CoTaskMemFree(copy);
	copy = NULL;
	if (METHOD(boxed, 31, HRESULT (WINAPI *)(object *, UINT32 *, INT64 **))(boxed, &count, &wrong) != (HRESULT)0x80020005 || wrong) return 117;
	if (METHOD(boxed, 0, query_method)(boxed, &reference_array_int32, (void **)&reference) != S_OK ||
		METHOD(reference, 6, HRESULT (WINAPI *)(object *, UINT32 *, INT32 **))(reference, &count, &copy) != S_OK || count != 3 || copy[1] != 2)
		return 118;
	CoTaskMemFree(copy);
	METHOD(reference, 2, release_method)(reference);
	METHOD(boxed, 2, release_method)(boxed);
	METHOD(statics_face, 2, release_method)(statics_face);
	return 0;
}

/* Windows.Foundation.Collections.PropertySet: each one a program activates is its own map, which keeps the boxes put in it. */
static int check_property_sets(void)
{
	typedef HRESULT (WINAPI *insert_method)(object *, void *, object *, BYTE *);
	struct reference class_name = {1, 42, {0, 0}, L"Windows.Foundation.Collections.PropertySet"};
	struct reference key = {1, 5, {0, 0}, L"Score"};
	object *first = NULL, *second = NULL, *first_map = NULL, *second_map = NULL, *maker, *boxed = NULL, *found = NULL;
	if (RoActivateInstance(&class_name, (void **)&first) != S_OK || !first || RoActivateInstance(&class_name, (void **)&second) != S_OK ||
		!second || first == second) return 120;
	if (METHOD(first, 0, query_method)(first, &property_map, (void **)&first_map) != S_OK ||
		METHOD(second, 0, query_method)(second, &property_map, (void **)&second_map) != S_OK) return 121;
	maker = statics(L"Windows.Foundation.PropertyValue", &property_value_statics);
	if (!maker || METHOD(maker, 10, HRESULT (WINAPI *)(object *, INT32, object **))(maker, 42, &boxed) != S_OK) return 122;
	BYTE replaced = 1;
	if (METHOD(first_map, 10, insert_method)(first_map, &key, boxed, &replaced) != S_OK || replaced) return 123;
	UINT32 size = 0;
	INT32 score = 0;
	if (METHOD(first_map, 7, HRESULT (WINAPI *)(object *, UINT32 *))(first_map, &size) != S_OK || size != 1 ||
		METHOD(first_map, 6, HRESULT (WINAPI *)(object *, void *, object **))(first_map, &key, &found) != S_OK || !found ||
		METHOD(found, 11, HRESULT (WINAPI *)(object *, INT32 *))(found, &score) != S_OK || score != 42) return 124;
	if (METHOD(second_map, 7, HRESULT (WINAPI *)(object *, UINT32 *))(second_map, &size) != S_OK || size != 0) return 125;
	METHOD(found, 2, release_method)(found);
	METHOD(boxed, 2, release_method)(boxed);
	METHOD(maker, 2, release_method)(maker);
	METHOD(first_map, 2, release_method)(first_map);
	METHOD(second_map, 2, release_method)(second_map);
	METHOD(first, 2, release_method)(first);
	METHOD(second, 2, release_method)(second);
	return 0;
}

static int check_app_languages(void)
{
	object *factory = statics(L"Windows.Globalization.ApplicationLanguages", &app_languages_statics), *view = NULL;
	if (!factory) return 90;
	if (METHOD(factory, 8, object_method)(factory, NULL) != E_POINTER ||
		METHOD(factory, 8, object_method)(factory, &view) != S_OK || !view) return 91;
	METHOD(factory, 2, release_method)(factory);
	ULONG count, capacity = LOCALE_NAME_MAX_LENGTH + 1;
	WCHAR preferred[LOCALE_NAME_MAX_LENGTH + 1];
	if (!GetUserPreferredUILanguages(MUI_LANGUAGE_NAME, &count, preferred, &capacity) || !count) return 92;
	UINT32 size = 0;
	if (METHOD(view, 7, HRESULT (WINAPI *)(object *, UINT32 *))(view, &size) != S_OK || !size) return 93;
	void *name = NULL;
	if (METHOD(view, 6, HRESULT (WINAPI *)(object *, UINT32, void **))(view, 0, &name) != S_OK || !name ||
		lstrcmpW(WindowsGetStringRawBuffer(name, NULL), preferred)) return 94;
	WindowsDeleteString(name);
	if (METHOD(view, 6, HRESULT (WINAPI *)(object *, UINT32, void **))(view, size, &name) != (HRESULT)0x8000000b || name) return 95;
	METHOD(view, 2, release_method)(view);
	return 0;
}

/* GlobalizationPreferences: what the user's locale says, one name in each list, and the languages ApplicationLanguages gives; setting
 * them is refused. */
static const GUID globalization_statics = {0x01bf4326, 0xed37, 0x4e96, {0xb0, 0xe9, 0xc1, 0x34, 0x0d, 0x1e, 0xa1, 0x58}};
static const GUID globalization_statics2 = {0xfcce85f1, 0x4300, 0x4cd0, {0x9c, 0xac, 0x1a, 0x8e, 0x7b, 0x7e, 0x18, 0xf4}};

static BOOL first_is(object *list, const WCHAR *expected)
{
	UINT32 size = 0;
	void *name = NULL;
	BOOL same = METHOD(list, 7, HRESULT (WINAPI *)(object *, UINT32 *))(list, &size) == S_OK && size == 1 &&
		METHOD(list, 6, HRESULT (WINAPI *)(object *, UINT32, void **))(list, 0, &name) == S_OK && name &&
		!lstrcmpW(WindowsGetStringRawBuffer(name, NULL), expected);
	WindowsDeleteString(name);
	METHOD(list, 2, release_method)(list);
	return same;
}

static int check_globalization(void)
{
	object *preferences = statics(L"Windows.System.UserProfile.GlobalizationPreferences", &globalization_statics), *list = NULL;
	WCHAR text[16];
	UINT32 number = 0;
	if (!preferences) return 130;
	if (METHOD(preferences, 6, object_method)(preferences, &list) != S_OK || !list) return 131;
	GetLocaleInfoEx(LOCALE_NAME_USER_DEFAULT, LOCALE_ICALENDARTYPE | LOCALE_RETURN_NUMBER, (WCHAR *)&number, 2);
	if (number == 1 && !first_is(list, L"GregorianCalendar")) return 132;
	GetLocaleInfoEx(LOCALE_NAME_USER_DEFAULT, LOCALE_ITIME | LOCALE_RETURN_NUMBER, (WCHAR *)&number, 2);
	if (METHOD(preferences, 7, object_method)(preferences, &list) != S_OK || !first_is(list, number ? L"24HourClock" : L"12HourClock"))
		return 133;
	GetLocaleInfoEx(LOCALE_NAME_USER_DEFAULT, LOCALE_SINTLSYMBOL, text, ARRAYSIZE(text));
	if (METHOD(preferences, 8, object_method)(preferences, &list) != S_OK || !first_is(list, text)) return 134;
	UINT32 size = 0;
	if (METHOD(preferences, 9, object_method)(preferences, &list) != S_OK ||
		METHOD(list, 7, HRESULT (WINAPI *)(object *, UINT32 *))(list, &size) != S_OK || !size) return 135;
	METHOD(list, 2, release_method)(list);
	void *region = NULL;
	GetLocaleInfoEx(LOCALE_NAME_USER_DEFAULT, LOCALE_SISO3166CTRYNAME, text, ARRAYSIZE(text));
	if (METHOD(preferences, 10, HRESULT (WINAPI *)(object *, void **))(preferences, &region) != S_OK ||
		lstrcmpW(WindowsGetStringRawBuffer(region, NULL), text)) return 136;
	WindowsDeleteString(region);
	INT32 day = -1;
	GetLocaleInfoEx(LOCALE_NAME_USER_DEFAULT, LOCALE_IFIRSTDAYOFWEEK | LOCALE_RETURN_NUMBER, (WCHAR *)&number, 2);
	if (METHOD(preferences, 11, number_method)(preferences, &day) != S_OK || day != (INT32)((number + 1) % 7)) return 137;
	object *setter = NULL;
	struct reference italy = {1, 2, {0, 0}, L"IT"};
	BYTE done = 1;
	if (METHOD(preferences, 0, query_method)(preferences, &globalization_statics2, (void **)&setter) != S_OK ||
		METHOD(setter, 6, HRESULT (WINAPI *)(object *, void *, BYTE *))(setter, &italy, &done) != S_OK || done) return 138;
	METHOD(setter, 2, release_method)(setter);
	METHOD(preferences, 2, release_method)(preferences);
	return 0;
}

int raven_entry(void)
{
	/* Programs that use the Windows Runtime use COM as well, as Office does. */
	CoTaskMemFree(NULL);
	if (FAILED(RoInitialize(1))) return 1;

	object *retail = statics(L"Windows.System.Profile.RetailInfo", &retail_info);
	if (!retail) return 2;
	BYTE flag = 1;
	if (METHOD(retail, 6, flag_method)(retail, &flag) != S_OK || flag) return 3;
	object *properties = NULL;
	if (METHOD(retail, 7, object_method)(retail, &properties) != S_OK || !properties) return 4;
	INT32 size = -1;
	if (METHOD(properties, 7, number_method)(properties, &size) != S_OK || size) return 5;
	METHOD(properties, 2, release_method)(properties);
	object *shared = statics(L"Windows.System.Profile.SharedModeSettings", &shared_mode);
	flag = 1;
	if (!shared || METHOD(shared, 6, flag_method)(shared, &flag) != S_OK || flag) return 6;

	object *network = statics(L"Windows.Networking.Connectivity.NetworkInformation", &network_information);
	if (!network) return 7;
	object *profiles = NULL;
	if (METHOD(network, 6, object_method)(network, &profiles) != S_OK || !profiles) return 8;
	object *view = NULL, *iterable = NULL;
	if (METHOD(profiles, 0, query_method)(profiles, &profile_view, (void **)&view) != S_OK) return 9;
	if (METHOD(profiles, 0, query_method)(profiles, &profile_iterable, (void **)&iterable) != S_OK) return 10;
	size = -1;
	if (METHOD(view, 7, number_method)(view, &size) != S_OK || size > 1) return 11;
	object *internet = NULL;
	if (METHOD(network, 7, object_method)(network, &internet) != S_OK || (size == 1) != (internet != NULL)) return 12;
	if (internet) {
		INT32 level = -1;
		if (METHOD(internet, 7, number_method)(internet, &level) != S_OK || level != 3) return 13;
		object *cost = NULL;
		if (METHOD(internet, 9, object_method)(internet, &cost) != S_OK || !cost) return 14;
		INT32 type = -1;
		if (METHOD(cost, 6, number_method)(cost, &type) != S_OK || type != 1) return 15;
		object *again = NULL;
		if (METHOD(internet, 0, query_method)(internet, &connection_profile, (void **)&again) != S_OK) return 16;
	}
	INT64 token = 0;
	if (METHOD(network, 12, event_method)(network, &handler, &token) != S_OK || !token) return 17;
	METHOD(iterable, 2, release_method)(iterable);
	METHOD(view, 2, release_method)(view);
	METHOD(profiles, 2, release_method)(profiles);

	object *web = statics(L"Windows.Security.Authentication.Web.Core.WebAuthenticationCoreManager", &web_core);
	if (!web) return 18;
	struct reference provider_id = {1, 27, {0, 0}, L"https://login.microsoft.com"};
	object *operation = NULL;
	if (METHOD(web, 11, string_method)(web, &provider_id, &operation) != S_OK || !operation) return 19;
	object *typed = NULL, *info = NULL;
	if (METHOD(operation, 0, query_method)(operation, &provider_operation, (void **)&typed) != S_OK) return 21;
	if (METHOD(operation, 0, query_method)(operation, &async_info, (void **)&info) != S_OK) return 22;
	INT32 status = -1;
	if (METHOD(info, 7, number_method)(info, &status) != S_OK || status != 1) return 23;
	if (METHOD(operation, 6, handler_method)(operation, &handler) != S_OK || completion_status != 1 || completed_operation != operation) return 24;
	if (METHOD(operation, 6, handler_method)(operation, &handler) == S_OK) return 25;
	object *provider = (object *)1;
	if (METHOD(operation, 8, object_method)(operation, &provider) != S_OK || provider) return 26;
	METHOD(info, 2, release_method)(info);
	METHOD(typed, 2, release_method)(typed);
	METHOD(operation, 2, release_method)(operation);
	if (!statics(L"Windows.Security.Authentication.OnlineId.OnlineIdSystemAuthenticator", &online_id)) return 27;
	object *requests = statics(L"Windows.Security.Authentication.OnlineId.OnlineIdServiceTicketRequest", &ticket_request_factory);
	struct reference service = {1, 12, {0, 0}, L"ssl.live.com"};
	object *request = NULL;
	void *named = NULL;
	if (!requests || METHOD(requests, 6, HRESULT (WINAPI *)(object *, void *, void *, object **))(requests, &service, NULL, &request) != S_OK)
		return 54;
	if (METHOD(request, 6, object_method)(request, (object **)&named) != S_OK || !named) return 55;
	METHOD(request, 2, release_method)(request);

	object *core = statics(L"Windows.ApplicationModel.Core.CoreApplication", &core_application);
	if (!core) return 28;
	void *id = (void *)1;
	if (METHOD(core, 6, object_method)(core, (object **)&id) != (HRESULT)0x80073d54 || id) return 29;
	token = 0;
	if (METHOD(core, 7, event_method)(core, &handler, &token) != S_OK || !token) return 30;
	object *core2 = statics(L"Windows.ApplicationModel.Core.CoreApplication", &core_application2);
	if (!core2 || METHOD(core2, 12, HRESULT (WINAPI *)(object *, BYTE))(core2, 1) != S_OK) return 31;
	object *languages = statics(L"Windows.Globalization.Language", &language_statics);
	object *language_maker = statics(L"Windows.Globalization.Language", &language_factory);
	struct reference tag = {1, 5, {0, 0}, L"en-US"}, bad_tag = {1, 3, {0, 0}, L"e!x"};
	BYTE well_formed = 0;
	object *language = NULL;
	if (!languages || !language_maker) return 63;
	if (METHOD(languages, 6, HRESULT (WINAPI *)(object *, void *, BYTE *))(languages, &tag, &well_formed) != S_OK || !well_formed) return 64;
	if (METHOD(languages, 6, HRESULT (WINAPI *)(object *, void *, BYTE *))(languages, &bad_tag, &well_formed) != S_OK || well_formed) return 65;
	if (METHOD(language_maker, 6, HRESULT (WINAPI *)(object *, void *, object **))(language_maker, &tag, &language) != S_OK || !language) return 66;
	METHOD(language, 2, release_method)(language);
	int failure = check_properties(core);
	if (!failure)
		failure = check_search();
	if (!failure)
		failure = check_analytics();
	if (!failure)
		failure = check_metadata();
	if (!failure)
		failure = check_app_languages();
	if (!failure)
		failure = check_globalization();
	if (!failure)
		failure = check_property_values();
	if (!failure)
		failure = check_media_device();
	return failure ? failure : check_property_sets();
}
