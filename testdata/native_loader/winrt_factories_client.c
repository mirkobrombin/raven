/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 *
 * The classes a program serves itself to the Windows Runtime, the end of an apartment its objects wait for, and errors passed on as others.
 * The exit code names the first check that failed. */
#include <windows.h>
#include <roapi.h>
#include <winstring.h>

typedef struct {
	const void *const *table;
} object;

static LONG references = 1, made, ended;
static UINT64 ended_apartment;

static HRESULT WINAPI object_query(object *self, const GUID *iid, void **out)
{
	(void)iid;
	*out = self;
	InterlockedIncrement(&references);
	return S_OK;
}

static ULONG WINAPI object_add(object *self)
{
	(void)self;
	return InterlockedIncrement(&references);
}

static ULONG WINAPI object_release(object *self)
{
	(void)self;
	return InterlockedDecrement(&references);
}

static HRESULT WINAPI object_ended(object *self, UINT64 apartment)
{
	(void)self;
	++ended;
	ended_apartment = apartment;
	return S_OK;
}

static HRESULT WINAPI object_nothing(object *self)
{
	(void)self;
	return E_NOTIMPL;
}

static HRESULT WINAPI object_activate(object *self, object **out)
{
	++made;
	return object_query(self, NULL, (void **)out);
}

static const void *const factory_table[] = {object_query, object_add, object_release, object_nothing, object_nothing, object_nothing, object_activate};
static const void *const shutdown_table[] = {object_query, object_add, object_release, object_ended};
static object factory = {factory_table}, waiting = {shutdown_table};

static HRESULT WINAPI get_factory(HSTRING name, IActivationFactory **out)
{
	(void)name;
	return object_query(&factory, NULL, (void **)out);
}

static int factories(void)
{
	static const GUID any = {0x00000035, 0, 0, {0xc0, 0, 0, 0, 0, 0, 0, 0x46}};
	PFNGETACTIVATIONFACTORY functions[2] = {get_factory, get_factory};
	RO_REGISTRATION_COOKIE cookie = NULL, other = NULL;
	HSTRING names[2];
	void *found = NULL;
	IInspectable *instance = NULL;
	WindowsCreateString(L"Raven.Test.One", 14, &names[0]);
	WindowsCreateString(L"Raven.Test.Two", 14, &names[1]);
	if (RoGetActivationFactory(names[1], &any, &found) != REGDB_E_CLASSNOTREG)
		return 10;
	if (RoRegisterActivationFactories(names, functions, 2, &cookie) || !cookie || RoGetActivationFactory(names[1], &any, &found) || found != &factory)
		return 11;
	if (RoActivateInstance(names[0], &instance) || made != 1)
		return 12;
	if (RoRegisterActivationFactories(names, functions, 1, &other) != CO_E_OBJISREG || other)
		return 13;
	RoRevokeActivationFactories(cookie);
	return RoGetActivationFactory(names[0], &any, &found) == REGDB_E_CLASSNOTREG ? 0 : 14;
}

static int apartments(HMODULE combase)
{
	UINT64 number = 0, again = 0, registered = 0;
	APARTMENT_SHUTDOWN_REGISTRATION_COOKIE first, second;
	const LONG before = references;
	(void)combase;
	if (RoGetApartmentIdentifier(&number) || !number || RoGetApartmentIdentifier(&again) || again != number)
		return 20;
	if (RoRegisterForApartmentShutdown((IApartmentShutdown *)&waiting, &registered, &first) || registered != number || references != before + 1)
		return 21;
	if (RoRegisterForApartmentShutdown((IApartmentShutdown *)&waiting, &registered, &second) || RoUnregisterForApartmentShutdown(second) ||
		references != before + 1 || RoUnregisterForApartmentShutdown(second) != E_INVALIDARG)
		return 22;
	/* Only the last of the initializations ends the apartment. */
	if (RoInitialize(RO_INIT_MULTITHREADED) != S_FALSE)
		return 23;
	RoUninitialize();
	if (ended)
		return 24;
	RoUninitialize();
	if (ended != 1 || ended_apartment != number || references != before || RoGetApartmentIdentifier(&again) != CO_E_NOTINITIALIZED)
		return 25;
	return RoInitialize(RO_INIT_MULTITHREADED) || RoGetApartmentIdentifier(&again) || again == number ? 26 : 0;
}

static int errors(HMODULE combase)
{
	typedef BOOL (WINAPI *transform_call)(HRESULT, HRESULT, HSTRING);
	typedef HRESULT (WINAPI *matching_call)(HRESULT, object **);
	typedef HRESULT (WINAPI *capture_call)(HRESULT);
	typedef HRESULT (WINAPI *details_call)(object *, BSTR *, HRESULT *, BSTR *, BSTR *);
	const transform_call transform = (transform_call)GetProcAddress(combase, "RoTransformError");
	const matching_call matching = (matching_call)GetProcAddress(combase, "RoGetMatchingRestrictedErrorInfo");
	const capture_call capture = (capture_call)GetProcAddress(combase, "RoCaptureErrorContext");
	BSTR description, message, capability;
	HRESULT code = S_OK;
	HSTRING text;
	object *info = NULL;
	if (!transform || !matching || !capture)
		return 30;
	WindowsCreateString(L"passed on", 9, &text);
	if (transform(E_FAIL, E_FAIL, text) || !transform(E_FAIL, E_ACCESSDENIED, text) || matching(E_ACCESSDENIED, &info) || !info)
		return 31;
	if (((details_call)info->table[3])(info, &description, &code, &message, &capability) || code != E_ACCESSDENIED || lstrcmpW(message, L"passed on"))
		return 32;
	/* An error of another result is not the one asked for. */
	if (capture(E_INVALIDARG) || matching(E_OUTOFMEMORY, &info) || ((details_call)info->table[3])(info, &description, &code, &message, &capability) ||
		code != E_OUTOFMEMORY || message)
		return 33;
	return 0;
}

int raven_entry(void)
{
	HMODULE combase = LoadLibraryW(L"combase.dll");
	UINT64 none;
	int failed;
	if (RoGetApartmentIdentifier(&none) != CO_E_NOTINITIALIZED || RoInitialize(RO_INIT_MULTITHREADED))
		return 1;
	failed = factories();
	if (!failed)
		failed = apartments(combase);
	return failed ? failed : errors(combase);
}
