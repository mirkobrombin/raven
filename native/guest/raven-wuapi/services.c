/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven wuapi component: the services updates come from: Windows Update itself and those programs add, such as the one for the maker's other
 * programs. The added ones are keys of the registry. */
#include "wuapi.h"

#define SERVICES_KEY UPDATE_KEY L"\\Services"
#define WINDOWS_UPDATE L"9482f4b4-e343-43b6-b170-9a65bc822c77"
#define MICROSOFT_UPDATE L"7971f918-a847-4430-9279-4a52d1efe18d"
/* The first of January 2003 and of 5254, between which the system's own service says it holds. */
#define ISSUED 37622.0
#define EXPIRES 1225194.0

enum { STATE_UNKNOWN = 1, STATE_PENDING, STATE_KNOWN };

static BOOL service_known(const WCHAR *id)
{
	WCHAR path[ARRAYSIZE(SERVICES_KEY) + 40];
	HKEY key;
	if (!lstrcmpiW(id, WINDOWS_UPDATE))
		return TRUE;
	wsprintfW(path, SERVICES_KEY L"\\%s", id);
	if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, path, 0, KEY_READ, &key))
		return FALSE;
	RegCloseKey(key);
	return TRUE;
}

static HRESULT service_set(const WCHAR *id, const WCHAR *name, DWORD value)
{
	WCHAR path[ARRAYSIZE(SERVICES_KEY) + 40];
	wsprintfW(path, SERVICES_KEY L"\\%s", id);
	return HRESULT_FROM_WIN32(RegSetKeyValueW(HKEY_LOCAL_MACHINE, path, name, REG_DWORD, &value, sizeof value));
}

/* ---- a service ---- */

typedef struct {
	thing base;
	WCHAR id[37];
	BOOL windows;
} service;

static HRESULT WINAPI service_get_Name(service *self, BSTR *out) { return out ? give_text(out, self->windows ? L"Windows Update" : L"Microsoft Update") : E_POINTER; }

static HRESULT WINAPI service_get_ContentValidationCert(service *self, VARIANT *out)
{
	if (!out)
		return E_POINTER;
	VariantInit(out);
	out->parray = SafeArrayCreateVector(VT_UI1, 0, 0);
	if (!out->parray)
		return E_OUTOFMEMORY;
	out->vt = VT_ARRAY | VT_UI1;
	return S_OK;
}

static HRESULT WINAPI service_get_ExpirationDate(service *self, DATE *out) { return out ? (*out = EXPIRES, S_OK) : E_POINTER; }
static HRESULT WINAPI service_get_IssueDate(service *self, DATE *out) { return out ? (*out = ISSUED, S_OK) : E_POINTER; }
static HRESULT WINAPI service_no(service *self, VARIANT_BOOL *out) { return out ? (*out = VARIANT_FALSE, S_OK) : E_POINTER; }
static HRESULT WINAPI service_yes(service *self, VARIANT_BOOL *out) { return out ? (*out = VARIANT_TRUE, S_OK) : E_POINTER; }

static HRESULT WINAPI service_get_IsRegisteredWithAU(service *self, VARIANT_BOOL *out)
{
	WCHAR path[ARRAYSIZE(SERVICES_KEY) + 40];
	DWORD value = 0, size = sizeof value;
	if (!out)
		return E_POINTER;
	wsprintfW(path, SERVICES_KEY L"\\%s", self->id);
	RegGetValueW(HKEY_LOCAL_MACHINE, path, L"RegisteredWithAU", RRF_RT_REG_DWORD, NULL, &value, &size);
	*out = value ? VARIANT_TRUE : VARIANT_FALSE;
	return S_OK;
}

static HRESULT WINAPI service_get_RedirectUrls(service *self, IDispatch **out) { return out ? give_new(list_new(LIST_STRINGS, TRUE, NULL), out) : E_POINTER; }
static HRESULT WINAPI service_get_ServiceID(service *self, BSTR *out) { return out ? give_text(out, self->id) : E_POINTER; }
static HRESULT WINAPI service_none(service *self, BSTR *out) { return out ? (*out = NULL, S_OK) : E_POINTER; }

static const void *const service_methods[] = {BASE, (void *)service_get_Name, (void *)service_get_ContentValidationCert, (void *)service_get_ExpirationDate,
	(void *)service_no, (void *)service_get_IsRegisteredWithAU, (void *)service_get_IssueDate, (void *)service_yes, (void *)service_get_RedirectUrls,
	(void *)service_get_ServiceID, (void *)service_no, (void *)service_yes, (void *)service_none, (void *)service_none, (void *)service_no};
static const thing_kind service_kind = {{&IID_IUpdateService, &IID_IUpdateService2}, service_members, ARRAYSIZE(service_members), NULL, .value = L"Name",
	.type = L"IUpdateService2"};

static HRESULT service_new(const WCHAR *id, IDispatch **out)
{
	service *const made = thing_new(sizeof *made, service_methods, &service_kind);
	if (made) {
		lstrcpynW(made->id, id, ARRAYSIZE(made->id));
		made->windows = !lstrcmpiW(id, WINDOWS_UPDATE);
	}
	return give_new(made, out);
}

/* ---- whether one is registered ---- */

typedef struct {
	thing base;
	WCHAR id[37];
} registration;

static HRESULT WINAPI registration_get_RegistrationState(registration *self, LONG *out)
{
	return out ? (*out = service_known(self->id) ? STATE_KNOWN : STATE_UNKNOWN, S_OK) : E_POINTER;
}

static HRESULT WINAPI registration_get_ServiceID(registration *self, BSTR *out) { return out ? give_text(out, self->id) : E_POINTER; }
static HRESULT WINAPI registration_get_IsPendingRegistrationWithAU(registration *self, VARIANT_BOOL *out) { return out ? (*out = VARIANT_FALSE, S_OK) : E_POINTER; }

static HRESULT WINAPI registration_get_Service(registration *self, IDispatch **out)
{
	if (!out)
		return E_POINTER;
	*out = NULL;
	return service_known(self->id) ? service_new(self->id, out) : S_OK;
}

static const void *const registration_methods[] = {BASE, (void *)registration_get_RegistrationState, (void *)registration_get_ServiceID,
	(void *)registration_get_IsPendingRegistrationWithAU, (void *)registration_get_Service};
static const thing_kind registration_kind = {{&IID_IUpdateServiceRegistration}, registration_members, ARRAYSIZE(registration_members), NULL,
	.value = L"RegistrationState", .type = L"IUpdateServiceRegistration"};

/* ---- the manager ---- */

typedef struct {
	thing base;
	BSTR client;
} manager;

static void manager_end(thing *base) { SysFreeString(((manager *)base)->client); }

KEEPS_TEXT(manager, ClientApplicationID, client)

static HRESULT WINAPI manager_get_Services(manager *self, IDispatch **out)
{
	list *made;
	IDispatch *one;
	HRESULT status;
	WCHAR name[40];
	DWORD index;
	HKEY key;
	if (!out)
		return E_POINTER;
	*out = NULL;
	made = list_new(LIST_FIXED, TRUE, &IID_IUpdateServiceCollection);
	if (!made)
		return E_OUTOFMEMORY;
	status = service_new(WINDOWS_UPDATE, &one);
	if (SUCCEEDED(status))
		status = list_take(made, one);
	if (!RegOpenKeyExW(HKEY_LOCAL_MACHINE, SERVICES_KEY, 0, KEY_READ, &key)) {
		for (index = 0; SUCCEEDED(status) && !RegEnumKeyW(key, index, name, ARRAYSIZE(name)); ++index) {
			if (lstrlenW(name) != 36 || !lstrcmpiW(name, WINDOWS_UPDATE))
				continue;
			status = service_new(name, &one);
			if (SUCCEEDED(status))
				status = list_take(made, one);
		}
		RegCloseKey(key);
	}
	if (FAILED(status))
		thing_Release(made);
	else
		*out = (IDispatch *)made;
	return status;
}

static HRESULT WINAPI manager_QueryServiceRegistration(manager *self, BSTR id, IDispatch **out)
{
	WCHAR read[37];
	registration *made;
	const HRESULT status = read_service(id, read);
	if (!out)
		return E_POINTER;
	*out = NULL;
	if (FAILED(status))
		return status;
	made = thing_new(sizeof *made, registration_methods, &registration_kind);
	if (made)
		lstrcpyW(made->id, read);
	return give_new(made, out);
}

/* The services whose description isn't in a file of the caller's are those the agent knows by their identifier. */
static HRESULT service_add(BSTR id, BOOL automatic)
{
	WCHAR read[37];
	const HRESULT status = read_service(id, read);
	if (FAILED(status))
		return status;
	if (lstrcmpW(read, WINDOWS_UPDATE) && lstrcmpW(read, MICROSOFT_UPDATE))
		return WU_E_DS_UNKNOWNSERVICE;
	return service_set(read, L"RegisteredWithAU", automatic);
}

static HRESULT WINAPI manager_AddService(manager *self, BSTR id, BSTR file, IDispatch **out)
{
	HRESULT status;
	if (!out)
		return E_POINTER;
	*out = NULL;
	status = service_add(id, FALSE);
	return FAILED(status) ? status : service_new(id, out);
}

/* The flags say whether to go on without a connection, at once, and whether automatic updates use the service too. */
static HRESULT WINAPI manager_AddService2(manager *self, BSTR id, LONG flags, BSTR file, IDispatch **out)
{
	HRESULT status;
	if (!out)
		return E_POINTER;
	*out = NULL;
	if (flags & ~7)
		return E_INVALIDARG;
	status = service_add(id, (flags & 4) != 0);
	return FAILED(status) ? status : manager_QueryServiceRegistration(self, id, out);
}

static HRESULT service_mark(BSTR id, BOOL automatic)
{
	WCHAR read[37];
	const HRESULT status = read_service(id, read);
	if (FAILED(status))
		return status;
	return service_known(read) ? service_set(read, L"RegisteredWithAU", automatic) : WU_E_DS_UNKNOWNSERVICE;
}

static HRESULT WINAPI manager_RegisterServiceWithAU(manager *self, BSTR id) { return service_mark(id, TRUE); }
static HRESULT WINAPI manager_UnregisterServiceWithAU(manager *self, BSTR id) { return service_mark(id, FALSE); }

static HRESULT WINAPI manager_RemoveService(manager *self, BSTR id)
{
	WCHAR read[37], path[ARRAYSIZE(SERVICES_KEY) + 40];
	const HRESULT status = read_service(id, read);
	if (FAILED(status))
		return status;
	if (!lstrcmpW(read, WINDOWS_UPDATE))
		return E_ACCESSDENIED;
	wsprintfW(path, SERVICES_KEY L"\\%s", read);
	return RegDeleteTreeW(HKEY_LOCAL_MACHINE, path) ? WU_E_DS_UNKNOWNSERVICE : S_OK;
}

static HRESULT WINAPI manager_AddScanPackageService(manager *self, BSTR name, BSTR file, LONG flags, IDispatch **out)
{
	return out ? (*out = NULL, WU_E_NOT_SUPPORTED) : E_POINTER;
}

static HRESULT WINAPI manager_SetOption(manager *self, BSTR name, VARIANT value) { return S_OK; }

static const void *const manager_methods[] = {BASE, (void *)manager_get_Services, (void *)manager_AddService, (void *)manager_RegisterServiceWithAU,
	(void *)manager_RemoveService, (void *)manager_UnregisterServiceWithAU, (void *)manager_AddScanPackageService, (void *)manager_SetOption,
	(void *)manager_get_ClientApplicationID, (void *)manager_put_ClientApplicationID, (void *)manager_QueryServiceRegistration, (void *)manager_AddService2};
static const thing_kind manager_kind = {{&IID_IUpdateServiceManager, &IID_IUpdateServiceManager2}, manager_members, ARRAYSIZE(manager_members), manager_end,
	.type = L"IUpdateServiceManager2"};

HRESULT manager_new(BSTR client, IDispatch **out)
{
	manager *const made = thing_new(sizeof *made, manager_methods, &manager_kind);
	if (made)
		set_text(&made->client, client);
	return give_new(made, out);
}

HRESULT manager_create(IDispatch **out) { return manager_new(NULL, out); }
