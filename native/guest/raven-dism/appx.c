/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* App packages, which dism /Online /Add-ProvisionedAppxPackage adds for every user: the packages it depends on first, as
 * /DependencyPackagePath names them, then the package itself. Each goes through the package manager of the Windows Runtime, as an
 * installer of packages does; its error ends the command. */
#define INITGUID
#define CINTERFACE
#define COBJMACROS
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <asyncinfo.h>
#include <roapi.h>
#include <winstring.h>
#include <windows.foundation.h>
#include <windows.management.deployment.h>
#include "dism.h"

typedef __x_ABI_CWindows_CFoundation_CIUriRuntimeClass uri_class;
typedef __x_ABI_CWindows_CFoundation_CIUriRuntimeClassFactory uri_factory;
typedef __x_ABI_CWindows_CManagement_CDeployment_CIPackageManager package_manager;
typedef __FIAsyncOperationWithProgress_2_Windows__CManagement__CDeployment__CDeploymentResult_DeploymentProgress deployment_operation;

static void release(void *object)
{
	if (object)
		IUnknown_Release((IUnknown *)object);
}

static HRESULT activate(const WCHAR *name, REFIID iid, void **object)
{
	HSTRING text = NULL;
	HRESULT result = WindowsCreateString(name, lstrlenW(name), &text);
	if (SUCCEEDED(result))
		result = RoGetActivationFactory(text, iid, object);
	WindowsDeleteString(text);
	return result;
}

/* The file as a file: address, as the package manager takes it. */
static HRESULT package_uri(const WCHAR *file, uri_class **uri)
{
	WCHAR path[MAX_PATH], url[8 + MAX_PATH] = L"file:///";
	const DWORD length = GetFullPathNameW(file, MAX_PATH, path, NULL);
	if (!length || length >= MAX_PATH)
		return HRESULT_FROM_WIN32(ERROR_BAD_PATHNAME);
	for (DWORD index = 0; index <= length; ++index)
		url[8 + index] = path[index] == L'\\' ? L'/' : path[index];
	uri_factory *factory = NULL;
	HSTRING text = NULL;
	HRESULT result = activate(L"Windows.Foundation.Uri", &IID___x_ABI_CWindows_CFoundation_CIUriRuntimeClassFactory, (void **)&factory);
	if (SUCCEEDED(result))
		result = WindowsCreateString(url, lstrlenW(url), &text);
	if (SUCCEEDED(result))
		result = factory->lpVtbl->CreateUri(factory, text, uri);
	WindowsDeleteString(text);
	release(factory);
	return result;
}

static HRESULT add(package_manager *manager, const WCHAR *file)
{
	uri_class *uri = NULL;
	deployment_operation *operation = NULL;
	IAsyncInfo *info = NULL;
	HRESULT result = package_uri(file, &uri), error = S_OK;
	if (SUCCEEDED(result))
		result = manager->lpVtbl->AddPackageAsync(manager, uri, NULL, 0, &operation);
	if (SUCCEEDED(result))
		result = IUnknown_QueryInterface((IUnknown *)operation, &IID_IAsyncInfo, (void **)&info);
	release(uri);
	release(operation);
	AsyncStatus status = Started;
	while (SUCCEEDED(result) && SUCCEEDED(result = IAsyncInfo_get_Status(info, &status)) && status == Started)
		Sleep(20);
	if (SUCCEEDED(result) && SUCCEEDED(result = IAsyncInfo_get_ErrorCode(info, &error)))
		result = error;
	release(info);
	return result;
}

DWORD add_appx_packages(const WCHAR *const *dependencies, int count, const WCHAR *package)
{
	package_manager *manager = NULL;
	IInspectable *instance = NULL;
	IActivationFactory *factory = NULL;
	HRESULT result = RoInitialize(RO_INIT_MULTITHREADED);
	if (SUCCEEDED(result) || result == S_FALSE)
		result = activate(L"Windows.Management.Deployment.PackageManager", &IID_IActivationFactory, (void **)&factory);
	if (SUCCEEDED(result))
		result = factory->lpVtbl->ActivateInstance(factory, &instance);
	if (SUCCEEDED(result))
		result = IInspectable_QueryInterface(instance, &IID___x_ABI_CWindows_CManagement_CDeployment_CIPackageManager, (void **)&manager);
	for (int index = 0; SUCCEEDED(result) && index <= count; ++index)
		result = add(manager, index < count ? dependencies[index] : package);
	release(manager);
	release(instance);
	release(factory);
	if (SUCCEEDED(result)) {
		say(L"The operation completed successfully.\r\n");
		return 0;
	}
	WCHAR text[] = L"Error: 0x00000000\r\n\r\nThe package could not be added.\r\n";
	for (int digit = 0; digit < 8; ++digit)
		text[9 + digit] = L"0123456789abcdef"[((DWORD)result >> (28 - 4 * digit)) & 15];
	say(text);
	return (DWORD)result;
}
