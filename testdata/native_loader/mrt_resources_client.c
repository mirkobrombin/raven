// Microsoft.Windows.ApplicationModel.Resources as Microsoft.UI.Xaml uses it, over the resources.pri beside the program that
// scripts/generate-pri-fixture.py writes, for a user who reads English (United States): a manager of the app's index and one of a file
// named relative to the program, the main map's values by name with and without a context whose language the app sets, the values a
// map does not hold, subtrees, a value by its index, files and embedded data, a candidate's qualifiers and the qualifiers' names, and
// loaders of the app's index and of a file. The exit code names the first check that failed.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <roapi.h>
#include <winstring.h>

typedef struct object object;
struct object {
	void **table;
};
#define CALL(self, place, type) ((type)(self)->table[place])

typedef HRESULT (WINAPI *query_method)(object *, const GUID *, void **);
typedef HRESULT (WINAPI *get_method)(object *, object **);
typedef HRESULT (WINAPI *string_method)(object *, HSTRING *);
typedef HRESULT (WINAPI *size_method)(object *, UINT32 *);
typedef HRESULT (WINAPI *number_method)(object *, INT32 *);
typedef HRESULT (WINAPI *by_name_method)(object *, HSTRING, object **);
typedef HRESULT (WINAPI *by_name_for_method)(object *, HSTRING, object *, object **);
typedef HRESULT (WINAPI *at_method)(object *, UINT32, object **);
typedef HRESULT (WINAPI *lookup_method)(object *, HSTRING, HSTRING *);
typedef HRESULT (WINAPI *insert_method)(object *, HSTRING, HSTRING, boolean *);
typedef HRESULT (WINAPI *bytes_method)(object *, UINT32 *, BYTE **);
typedef HRESULT (WINAPI *text_method)(object *, HSTRING, HSTRING *);
typedef HRESULT (WINAPI *two_names_method)(object *, HSTRING, HSTRING, object **);

static const GUID factory_iid = {0x00000035, 0x0000, 0x0000, {0xc0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x46}};
static const GUID manager_iid = {0xac2291ef, 0x81be, 0x5c99, {0xa0, 0xae, 0xbc, 0xee, 0x01, 0x80, 0xb8, 0xa8}};
static const GUID manager_factory_iid = {0xd6acf18f, 0x458a, 0x535b, {0xa5, 0xc4, 0xac, 0x2d, 0xc4, 0xe4, 0x90, 0x99}};
static const GUID known_names_iid = {0xdd6cdedc, 0x559b, 0x50c8, {0xac, 0x53, 0x82, 0xfe, 0x21, 0xf9, 0x15, 0xf3}};
static const GUID loader_iid = {0xbc3f76bf, 0xda46, 0x54cd, {0x87, 0x15, 0x8b, 0x8a, 0xaf, 0x16, 0xea, 0xac}};
static const GUID loader_factory_iid = {0x871f83aa, 0xfb34, 0x50d6, {0xb9, 0xb9, 0x2c, 0x35, 0xf3, 0xff, 0xc0, 0x04}};
static const GUID loader_statics_iid = {0xec9c894a, 0x1466, 0x5f2f, {0x8e, 0xee, 0xa7, 0x0c, 0xbb, 0x2b, 0x51, 0xbb}};
// IMap<String, String>.
static const GUID strings_iid = {0xf6d1f700, 0x49c2, 0x52ae, {0x81, 0x54, 0x82, 0x6f, 0x99, 0x08, 0x77, 0x3c}};

static HSTRING text(const WCHAR *value)
{
	HSTRING made = NULL;
	WindowsCreateString(value, (UINT32)lstrlenW(value), &made);
	return made;
}

static object *as(object *self, const GUID *iid)
{
	object *wanted = NULL;
	return self && SUCCEEDED(CALL(self, 0, query_method)(self, iid, (void **)&wanted)) ? wanted : NULL;
}

static object *factory_of(const WCHAR *name, const GUID *iid)
{
	object *factory = NULL;
	return SUCCEEDED(RoGetActivationFactory(text(name), iid, (void **)&factory)) ? factory : NULL;
}

static int ends_with(object *candidate, const WCHAR *expected)
{
	HSTRING value = NULL;
	if (!candidate || FAILED(CALL(candidate, 6, string_method)(candidate, &value)))
		return 0;
	UINT32 length = 0;
	const WCHAR *characters = WindowsGetStringRawBuffer(value, &length);
	const UINT32 tail = (UINT32)lstrlenW(expected);
	return length >= tail && lstrcmpiW(characters + length - tail, expected) == 0;
}

static int value_is(object *candidate, const WCHAR *expected)
{
	HSTRING value = NULL;
	return candidate && SUCCEEDED(CALL(candidate, 6, string_method)(candidate, &value)) &&
		lstrcmpW(WindowsGetStringRawBuffer(value, NULL), expected) == 0;
}

static object *value_of(object *map, const WCHAR *name)
{
	object *candidate = NULL;
	return SUCCEEDED(CALL(map, 9, by_name_method)(map, text(name), &candidate)) ? candidate : NULL;
}

int raven_entry(void)
{
	RoInitialize(RO_INIT_MULTITHREADED);
	const WCHAR *class_name = L"Microsoft.Windows.ApplicationModel.Resources.ResourceManager";
	object *factory = factory_of(class_name, &factory_iid), *made = NULL;
	if (!factory || FAILED(CALL(factory, 6, get_method)(factory, &made)))
		return 1;
	object *manager = as(made, &manager_iid), *main = NULL;
	if (!manager || FAILED(CALL(manager, 6, get_method)(manager, &main)) || !value_is(value_of(main, L"Resources/Greeting"), L"Hello"))
		return 2;

	object *nothing = (object *)1;
	if (value_of(main, L"Resources/Missing") ||
		FAILED(CALL(main, 13, by_name_method)(main, text(L"Resources/Missing"), &nothing)) || nothing)
		return 3;

	object *resources = NULL, *pair = NULL, *first = NULL, *none = (object *)1;
	UINT32 count = 0;
	HSTRING key = NULL;
	if (FAILED(CALL(main, 8, by_name_method)(main, text(L"Resources"), &resources)) || !resources ||
		FAILED(CALL(resources, 6, size_method)(resources, &count)) || count != 6 ||
		FAILED(CALL(resources, 11, at_method)(resources, 0, &pair)) || FAILED(CALL(pair, 6, string_method)(pair, &key)) ||
		lstrcmpW(WindowsGetStringRawBuffer(key, NULL), L"Greeting") || FAILED(CALL(pair, 7, get_method)(pair, &first)) ||
		!value_is(first, L"Hello") || FAILED(CALL(main, 8, by_name_method)(main, text(L"Nothing"), &none)) || none)
		return 4;

	object *context = NULL, *values = NULL, *strings, *italian = NULL;
	boolean replaced;
	if (FAILED(CALL(manager, 7, get_method)(manager, &context)) || FAILED(CALL(context, 6, get_method)(context, &values)) ||
		!(strings = as(values, &strings_iid)) ||
		FAILED(CALL(strings, 10, insert_method)(strings, text(L"Language"), text(L"it-IT"), &replaced)) ||
		FAILED(CALL(main, 14, by_name_for_method)(main, text(L"Resources/Greeting"), context, &italian)) || !value_is(italian, L"Ciao"))
		return 5;

	object *logo = value_of(main, L"Files/Assets/logo.txt"), *blob = value_of(main, L"Resources/Blob");
	INT32 kind = -1;
	UINT32 size = 0;
	BYTE *bytes = NULL;
	if (!logo || FAILED(CALL(logo, 8, number_method)(logo, &kind)) || kind != 1 || !ends_with(logo, L"\\Assets\\logo.scale-100.txt") ||
		!blob || FAILED(CALL(blob, 8, number_method)(blob, &kind)) || kind != 2 || FAILED(CALL(blob, 7, bytes_method)(blob, &size, &bytes)) ||
		size != 5 || bytes[0] != 0 || bytes[2] != 2 || bytes[4] != 0xff)
		return 6;

	object *qualifiers = NULL;
	HSTRING language = NULL;
	if (FAILED(CALL(italian, 9, get_method)(italian, &qualifiers)) ||
		FAILED(CALL(qualifiers, 6, lookup_method)(qualifiers, text(L"Language"), &language)) ||
		lstrcmpiW(WindowsGetStringRawBuffer(language, NULL), L"it-IT"))
		return 7;

	object *by_file = factory_of(class_name, &manager_factory_iid), *other = NULL, *other_main = NULL;
	if (!by_file || FAILED(CALL(by_file, 6, by_name_method)(by_file, text(L"resources.pri"), &other)) ||
		FAILED(CALL(other, 6, get_method)(other, &other_main)) || !value_is(value_of(other_main, L"Resources/Only"), L"plain"))
		return 8;

	object *known = factory_of(L"Microsoft.Windows.ApplicationModel.Resources.KnownResourceQualifierName", &known_names_iid);
	HSTRING name = NULL;
	if (!known || FAILED(CALL(known, 10, string_method)(known, &name)) || lstrcmpW(WindowsGetStringRawBuffer(name, NULL), L"Language"))
		return 9;

	const WCHAR *loader_name = L"Microsoft.Windows.ApplicationModel.Resources.ResourceLoader";
	object *loader_class = factory_of(loader_name, &factory_iid), *loader_made = NULL, *loader, *of_file = NULL;
	object *loader_maker = factory_of(loader_name, &loader_factory_iid), *loader_statics = factory_of(loader_name, &loader_statics_iid);
	HSTRING greeting = NULL, rooted = NULL, only = NULL, missing = NULL, path = NULL;
	if (!loader_class || FAILED(CALL(loader_class, 6, get_method)(loader_class, &loader_made)) || !(loader = as(loader_made, &loader_iid)) ||
		FAILED(CALL(loader, 6, text_method)(loader, text(L"Greeting"), &greeting)) || lstrcmpW(WindowsGetStringRawBuffer(greeting, NULL), L"Hello") ||
		FAILED(CALL(loader, 6, text_method)(loader, text(L"/Resources/Greeting"), &rooted)) ||
		lstrcmpW(WindowsGetStringRawBuffer(rooted, NULL), L"Hello") ||
		FAILED(CALL(loader, 6, text_method)(loader, text(L"Missing"), &missing)) || WindowsGetStringLen(missing))
		return 10;
	if (!loader_maker || FAILED(CALL(loader_maker, 7, two_names_method)(loader_maker, text(L"resources.pri"), text(L"Resources"), &of_file)) ||
		FAILED(CALL(of_file, 6, text_method)(of_file, text(L"Only"), &only)) || lstrcmpW(WindowsGetStringRawBuffer(only, NULL), L"plain") ||
		!loader_statics || FAILED(CALL(loader_statics, 6, string_method)(loader_statics, &path)) ||
		lstrcmpiW(WindowsGetStringRawBuffer(path, NULL) + WindowsGetStringLen(path) - 14, L"\\resources.pri"))
		return 11;
	return 0;
}
