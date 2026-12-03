// Windows.UI.Internal.Input.InputSite and ActivationConfigurationInputObject as the Windows App SDK's input layer uses them: a site made
// for an owner, which it holds, the activation configuration made from the site's activation face, and the configuration's two
// policies, each kept as it was set. The exit code names the first check that failed.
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
typedef HRESULT (WINAPI *create_method)(object *, object *, object **);
typedef HRESULT (WINAPI *get_method)(object *, INT32 *);
typedef HRESULT (WINAPI *put_method)(object *, INT32);

static const GUID site_factory_iid = {0x8ca0442d, 0xae80, 0x47b0, {0xaf, 0x23, 0x81, 0x3f, 0xc1, 0xda, 0x9c, 0xd0}};
static const GUID site_activation_iid = {0xf77d91d0, 0x46ca, 0x4464, {0x99, 0xc1, 0x89, 0x02, 0xae, 0xd1, 0x76, 0x80}};
static const GUID configuration_factory_iid = {0x4c8421ca, 0x3863, 0x5236, {0xb0, 0x9a, 0x75, 0x7c, 0xf6, 0x8c, 0x5f, 0xa5}};

enum { GET_ACTIVATE = 6, PUT_ACTIVATE, GET_EAT, PUT_EAT };

/* The owner a site reports to, counting the references taken on it. */
static LONG owner_references = 1;
static HRESULT WINAPI owner_query(object *self, const GUID *iid, void **out)
{
	*out = self;
	++owner_references;
	return S_OK;
}
static ULONG WINAPI owner_add_ref(object *self) { return (ULONG)++owner_references; }
static ULONG WINAPI owner_release(object *self) { return (ULONG)--owner_references; }
static void *owner_table[] = {(void *)owner_query, (void *)owner_add_ref, (void *)owner_release};
static object owner = {owner_table};

static void release(object *self)
{
	if (self)
		CALL(self, 2, release_method)(self);
}

static object *factory(const WCHAR *name, const GUID *iid)
{
	HSTRING class_name = NULL;
	object *made = NULL;
	if (FAILED(WindowsCreateString(name, (UINT32)lstrlenW(name), &class_name)))
		return NULL;
	if (FAILED(RoGetActivationFactory(class_name, iid, (void **)&made)))
		made = NULL;
	WindowsDeleteString(class_name);
	return made;
}

int raven_entry(void)
{
	object *sites = factory(L"Windows.UI.Internal.Input.InputSite", &site_factory_iid), *site = NULL, *activation = NULL;
	if (!sites)
		return 1;
	if (SUCCEEDED(CALL(sites, 6, create_method)(sites, NULL, &site)) || site)
		return 2;
	if (FAILED(CALL(sites, 6, create_method)(sites, &owner, &site)) || !site || owner_references < 2)
		return 3;
	if (FAILED(CALL(site, 0, query_method)(site, &site_activation_iid, (void **)&activation)) || !activation)
		return 4;

	object *configurations = factory(L"Windows.UI.Internal.Input.ActivationConfigurationInputObject", &configuration_factory_iid);
	object *configuration = NULL;
	if (!configurations)
		return 5;
	if (FAILED(CALL(configurations, 6, create_method)(configurations, activation, &configuration)) || !configuration)
		return 6;
	INT32 activate = -1, eat = -1;
	if (FAILED(CALL(configuration, GET_ACTIVATE, get_method)(configuration, &activate)) || activate ||
		FAILED(CALL(configuration, GET_EAT, get_method)(configuration, &eat)) || eat)
		return 7;
	if (FAILED(CALL(configuration, PUT_ACTIVATE, put_method)(configuration, 2)) ||
		FAILED(CALL(configuration, PUT_EAT, put_method)(configuration, 1)))
		return 8;
	if (FAILED(CALL(configuration, GET_ACTIVATE, get_method)(configuration, &activate)) || activate != 2 ||
		FAILED(CALL(configuration, GET_EAT, get_method)(configuration, &eat)) || eat != 1)
		return 9;
	if (SUCCEEDED(CALL(configuration, GET_ACTIVATE, get_method)(configuration, NULL)) ||
		SUCCEEDED(CALL(configuration, GET_EAT, get_method)(configuration, NULL)))
		return 10;

	release(configuration);
	release(configurations);
	release(activation);
	release(site);
	release(sites);
	if (owner_references != 1)
		return 11;
	return 0;
}
