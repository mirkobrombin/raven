/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* The classes of mstask.dll, and the calls by which other machines handed their tasks to this one, which nobody makes here. */
#define INITGUID
#include "mstask.h"

const GUID task_class = {0x148bd520, 0xa2ab, 0x11ce, {0xb1, 0x1f, 0x00, 0xaa, 0x00, 0x53, 0x05, 0x03}};
const GUID scheduler_class = {0x148bd52a, 0xa2ab, 0x11ce, {0xb1, 0x1f, 0x00, 0xaa, 0x00, 0x53, 0x05, 0x03}};

typedef struct factory {
	IClassFactory face;
	const GUID *makes;
} factory;

static HRESULT WINAPI factory_query(IClassFactory *face, REFIID iid, void **out)
{
	*out = IsEqualGUID(iid, &IID_IUnknown) || IsEqualGUID(iid, &IID_IClassFactory) ? face : NULL;
	return *out ? S_OK : E_NOINTERFACE;
}
static ULONG WINAPI factory_add(IClassFactory *face) { return 2; }
static ULONG WINAPI factory_release(IClassFactory *face) { return 1; }

static HRESULT WINAPI factory_create(IClassFactory *face, IUnknown *outer, REFIID iid, void **out)
{
	const factory *const self = CONTAINING_RECORD(face, factory, face);
	task *made;
	*out = NULL;
	if (outer)
		return CLASS_E_NOAGGREGATION;
	if (self->makes == &scheduler_class)
		return make_scheduler(iid, out);
	HRESULT status = make_task(L"", &made);
	if (SUCCEEDED(status)) {
		status = ITask_QueryInterface(&made->ITask_iface, iid, out);
		ITask_Release(&made->ITask_iface);
	}
	return status;
}

static HRESULT WINAPI factory_lock(IClassFactory *face, BOOL lock) { return S_OK; }
static IClassFactoryVtbl factory_calls = {factory_query, factory_add, factory_release, factory_create, factory_lock};
static factory factories[] = {{{&factory_calls}, &scheduler_class}, {{&factory_calls}, &task_class}};

HRESULT WINAPI DllGetClassObject(REFCLSID clsid, REFIID iid, void **out)
{
	if (!out)
		return E_INVALIDARG;
	*out = NULL;
	for (UINT at = 0; at < ARRAYSIZE(factories); ++at)
		if (IsEqualGUID(clsid, factories[at].makes))
			return factory_query(&factories[at].face, iid, out);
	return CLASS_E_CLASSNOTAVAILABLE;
}

HRESULT WINAPI DllCanUnloadNow(void) { return S_FALSE; }

void WINAPI ConvertAtJobsToTasks(void) {}
HRESULT WINAPI GetNetScheduleAccountInformation(const WCHAR *server, DWORD size, WCHAR *account)
{
	if (!account || !size)
		return E_INVALIDARG;
	/* The system's own account is told as nothing. */
	*account = 0;
	return S_FALSE;
}
HRESULT WINAPI SetNetScheduleAccountInformation(const WCHAR *server, const WCHAR *account, const WCHAR *password) { return E_NOTIMPL; }
DWORD WINAPI NetrJobAdd(const WCHAR *server, void *about, DWORD *id) { return ERROR_NOT_SUPPORTED; }
DWORD WINAPI NetrJobDel(const WCHAR *server, DWORD first, DWORD last) { return ERROR_NOT_SUPPORTED; }
DWORD WINAPI NetrJobEnum(const WCHAR *server, void *all, DWORD most, DWORD *count, DWORD *resume) { return ERROR_NOT_SUPPORTED; }
DWORD WINAPI NetrJobGetInfo(const WCHAR *server, DWORD id, void **about) { return ERROR_NOT_SUPPORTED; }
HRESULT WINAPI SAGetAccountInformation(const WCHAR *server, const WCHAR *job, DWORD size, WCHAR *account) { return E_NOTIMPL; }
HRESULT WINAPI SAGetNSAccountInformation(const WCHAR *server, DWORD size, WCHAR *account) { return E_NOTIMPL; }
HRESULT WINAPI SASetAccountInformation(const WCHAR *server, const WCHAR *job, const WCHAR *account, const WCHAR *password, DWORD flags) { return E_NOTIMPL; }
HRESULT WINAPI SASetNSAccountInformation(const WCHAR *server, const WCHAR *account, const WCHAR *password) { return E_NOTIMPL; }

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, void *reserved)
{
	if (reason == DLL_PROCESS_ATTACH)
		DisableThreadLibraryCalls(instance);
	return TRUE;
}
