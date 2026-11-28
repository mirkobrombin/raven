// Windows.ApplicationModel.Resources.ResourceLoader as an app uses it, over the resources.pri beside the program that
// scripts/generate-pri-fixture.py writes, for a user who reads English (United States): strings in the user's language, in English
// without a region, in the language the app was written in when the user's is missing, and with no language at all; kept in the map, in
// a data item and in a blob, in UTF-16, UTF-8 and ASCII; by name under the loader's subtree or from the root, through a loader made by
// name and one for the view, and by ms-resource URI. The exit code names the first check that failed.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <roapi.h>
#include <winstring.h>

typedef struct object object;
struct object {
	void **table;
};
#define CALL(self, place, type) ((type)(self)->table[place])

typedef ULONG (WINAPI *release_method)(object *);
typedef HRESULT (WINAPI *query_method)(object *, const GUID *, void **);
typedef HRESULT (WINAPI *make_method)(object *, object **);
typedef HRESULT (WINAPI *named_method)(object *, HSTRING, object **);
typedef HRESULT (WINAPI *lookup_method)(object *, HSTRING, HSTRING *);
typedef HRESULT (WINAPI *uri_method)(object *, object *, HSTRING *);

static const GUID loader_iid = {0x08524908, 0x16ef, 0x45ad, {0xa6, 0x02, 0x29, 0x36, 0x37, 0xd7, 0xe6, 0x1a}};
static const GUID loader2_iid = {0x10eb6ec6, 0x8138, 0x48c1, {0xbc, 0x65, 0xe1, 0xf1, 0x42, 0x07, 0x36, 0x7c}};
static const GUID factory_iid = {0xc33a3603, 0x69dc, 0x4285, {0xa0, 0x77, 0xd5, 0xc0, 0xe4, 0x7c, 0xcb, 0xe8}};
static const GUID statics_iid = {0xbf777ce1, 0x19c8, 0x49c2, {0x95, 0x3c, 0x47, 0xe9, 0x22, 0x7b, 0x33, 0x4e}};
static const GUID statics2_iid = {0x0cc04141, 0x6466, 0x4989, {0x94, 0x94, 0x0b, 0x82, 0xdf, 0xc5, 0x3f, 0x1f}};
static const GUID activation_iid = {0x00000035, 0x0000, 0x0000, {0xc0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x46}};
static const GUID uri_factory_iid = {0x44a9796f, 0x723e, 0x4fdf, {0xa2, 0x18, 0x03, 0x3e, 0x75, 0xb0, 0xc0, 0x84}};

#define NOT_NAMED ((HRESULT)0x80073b17)

struct reference {
	UINT32 flags, length, unused[2];
	const WCHAR *text;
};

/* A string the callee does not own, as the language projections pass them. */
static HSTRING text(struct reference *reference, const WCHAR *value)
{
	reference->flags = 1;
	reference->length = (UINT32)lstrlenW(value);
	reference->unused[0] = reference->unused[1] = 0;
	reference->text = value;
	return (HSTRING)reference;
}

static void release(object *self)
{
	if (self)
		CALL(self, 2, release_method)(self);
}

static object *factory(const WCHAR *name, const GUID *iid)
{
	struct reference class_name;
	object *out = NULL;
	return SUCCEEDED(RoGetActivationFactory(text(&class_name, name), iid, (void **)&out)) ? out : NULL;
}

/* The string a loader gives for a name is the one expected; an empty one for a name the index does not hold. */
static BOOL gives(object *loader, const WCHAR *name, const WCHAR *expected)
{
	struct reference key;
	HSTRING value = NULL;
	if (CALL(loader, 6, lookup_method)(loader, text(&key, name), &value) != S_OK)
		return FALSE;
	const BOOL same = !lstrcmpW(WindowsGetStringRawBuffer(value, NULL), expected);
	WindowsDeleteString(value);
	return same;
}

static object *uri(object *uris, const WCHAR *value)
{
	struct reference address;
	object *made = NULL;
	return CALL(uris, 6, named_method)(uris, text(&address, value), &made) == S_OK ? made : NULL;
}

/* The string an ms-resource URI names, through IResourceLoader2 of a loader or the statics: the result, and the string when it is S_OK. */
static HRESULT by_uri(object *self, object *uris, const WCHAR *address, const WCHAR *expected)
{
	object *made = uri(uris, address);
	HSTRING value = NULL;
	if (!made)
		return E_FAIL;
	HRESULT result = CALL(self, 6, uri_method)(self, made, &value);
	release(made);
	if (result == S_OK && lstrcmpW(WindowsGetStringRawBuffer(value, NULL), expected))
		result = E_UNEXPECTED;
	WindowsDeleteString(value);
	return result;
}

int raven_entry(void)
{
	static const WCHAR class_name[] = L"Windows.ApplicationModel.Resources.ResourceLoader";
	if (FAILED(RoInitialize(RO_INIT_MULTITHREADED))) return 1;
	object *activation = factory(class_name, &activation_iid), *made = factory(class_name, &factory_iid);
	object *statics = factory(class_name, &statics_iid), *statics2 = factory(class_name, &statics2_iid);
	object *uris = factory(L"Windows.Foundation.Uri", &uri_factory_iid);
	if (!activation || !made || !statics || !statics2) return 2;
	if (!uris) return 3;

	// The default loader reads under Resources.
	object *inspectable = NULL, *loader = NULL;
	if (CALL(activation, 6, make_method)(activation, &inspectable) != S_OK || !inspectable) return 4;
	if (CALL(inspectable, 0, query_method)(inspectable, &loader_iid, (void **)&loader) != S_OK) return 5;
	release(inspectable);
	// English (United States) itself, in a data item.
	if (!gives(loader, L"Greeting", L"Hello")) return 6;
	// Names are compared without regard to case.
	if (!gives(loader, L"greeting", L"Hello")) return 7;
	// No qualifier: the string for everyone, in a data item.
	if (!gives(loader, L"Only", L"plain")) return 8;
	// UTF-8 kept in the map.
	if (!gives(loader, L"Utf8", L"Grüße")) return 9;
	// Italian or German, neither the user's: German, the language the app was written in, from a blob.
	if (!gives(loader, L"Fallback", L"Hallo")) return 10;
	// ASCII in a scope below Resources.
	if (!gives(loader, L"Nested/Deep", L"deep value")) return 11;
	// From the root of the map: English without a region suits English (United States) better than Italian does.
	if (!gives(loader, L"/Errors/Message", L"Error")) return 12;
	// A name the index does not hold.
	if (!gives(loader, L"Missing", L"")) return 13;

	// A loader made by name reads under that subtree, a name with a slash in it as well.
	object *errors = NULL, *nested = NULL;
	struct reference name;
	if (CALL(made, 6, named_method)(made, text(&name, L"Errors"), &errors) != S_OK || !errors) return 14;
	if (!gives(errors, L"Message", L"Error")) return 15;
	if (CALL(statics2, 9, named_method)(statics2, text(&name, L"Resources/Nested"), &nested) != S_OK || !nested) return 16;
	if (!gives(nested, L"Deep", L"deep value")) return 17;
	object *view = NULL;
	if (CALL(statics2, 6, make_method)(statics2, &view) != S_OK || !view) return 18;
	if (!gives(view, L"Only", L"plain")) return 19;

	// ms-resource URIs: from the root of the primary map, under Resources, from the root of the map named by its name.
	if (by_uri(statics, uris, L"ms-resource:///Errors/Message", L"Error") != S_OK) return 20;
	if (by_uri(statics, uris, L"ms-resource:Greeting", L"Hello") != S_OK) return 21;
	if (by_uri(statics, uris, L"ms-resource://RavenTest/Resources/Only", L"plain") != S_OK) return 22;
	if (by_uri(statics, uris, L"ms-resource:///Resources/Missing", L"") != NOT_NAMED) return 23;
	object *loader2 = NULL;
	if (CALL(loader, 0, query_method)(loader, &loader2_iid, (void **)&loader2) != S_OK) return 24;
	if (by_uri(loader2, uris, L"ms-resource:///Resources/Nested/Deep", L"deep value") != S_OK) return 25;

	release(loader2);
	release(view);
	release(nested);
	release(errors);
	if (CALL(loader, 2, release_method)(loader) != 0) return 26;
	release(uris);
	release(statics2);
	release(statics);
	release(made);
	release(activation);
	RoUninitialize();
	return 0;
}
