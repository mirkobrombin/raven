#define INITGUID
#define WIN32_LEAN_AND_MEAN
#define CINTERFACE
#define COBJMACROS
#include <windows.h>
#include <asyncinfo.h>
#include <roapi.h>
#include <shellapi.h>
#include <winstring.h>
#include <windows.foundation.h>
#include <windows.management.deployment.h>
#include <wintrust.h>

typedef __x_ABI_CWindows_CFoundation_CIUriRuntimeClass uri_class;
typedef __x_ABI_CWindows_CFoundation_CIUriRuntimeClassFactory uri_factory;
typedef __x_ABI_CWindows_CManagement_CDeployment_CIPackageManager package_manager;
typedef __FIAsyncOperationWithProgress_2_Windows__CManagement__CDeployment__CDeploymentResult_DeploymentProgress deployment_operation;

static void report_status(HRESULT result)
{
	char text[] = "Deployment status 0x00000000\n";
	static const char digits[] = "0123456789abcdef";
	for (unsigned index = 0; index < 8; ++index)
		text[20 + index] = digits[((DWORD)result >> (28 - 4 * index)) & 15];
	DWORD written;
	WriteFile(GetStdHandle(STD_OUTPUT_HANDLE), text, sizeof(text) - 1, &written, NULL);
}

static HRESULT package_uri(const WCHAR *file, uri_class **uri)
{
	WCHAR path[MAX_PATH];
	DWORD length = GetModuleFileNameW(NULL, path, ARRAYSIZE(path));
	if (!length || length == ARRAYSIZE(path))
		return E_FAIL;
	while (length && path[length - 1] != L'\\')
		--length;
	if (!length || length + lstrlenW(file) + 1 > ARRAYSIZE(path))
		return E_FAIL;
	lstrcpyW(path + length, file);
	if (GetFileAttributesW(path) == INVALID_FILE_ATTRIBUTES)
		return E_FAIL;

	WCHAR url[8 + MAX_PATH];
	lstrcpyW(url, L"file:///");
	for (const WCHAR *at = path; *at; ++at)
		url[8 + (at - path)] = *at == L'\\' ? L'/' : *at;
	url[8 + lstrlenW(path)] = 0;

	static const WCHAR name[] = L"Windows.Foundation.Uri";
	HSTRING text = NULL;
	HRESULT result = WindowsCreateString(name, ARRAYSIZE(name) - 1, &text);
	uri_factory *factory = NULL;
	if (SUCCEEDED(result))
		result = RoGetActivationFactory(text, &IID___x_ABI_CWindows_CFoundation_CIUriRuntimeClassFactory, (void **)&factory);
	WindowsDeleteString(text);
	if (FAILED(result))
		return result;
	text = NULL;
	result = WindowsCreateString(url, lstrlenW(url), &text);
	if (SUCCEEDED(result))
		result = factory->lpVtbl->CreateUri(factory, text, uri);
	WindowsDeleteString(text);
	factory->lpVtbl->Release(factory);
	return result;
}

static int install(package_manager *manager, const WCHAR *file, HRESULT expected)
{
	uri_class *uri = NULL;
	if (FAILED(package_uri(file, &uri)))
		return 4;

	deployment_operation *operation = NULL;
	HRESULT result = manager->lpVtbl->AddPackageAsync(manager, uri, NULL, 0, &operation);
	uri->lpVtbl->Release(uri);
	if (result == E_NOTIMPL)
		return 5;
	if (FAILED(result) || !operation) {
		report_status(result);
		return 6;
	}
	IAsyncInfo *info = NULL;
	result = IUnknown_QueryInterface((IUnknown *)operation, &IID_IAsyncInfo, (void **)&info);
	IUnknown_Release((IUnknown *)operation);
	if (FAILED(result))
		return 7;
	AsyncStatus status = Started;
	for (int retry = 0; retry < 500 && status == Started; ++retry) {
		if (FAILED(IAsyncInfo_get_Status(info, &status)))
			return 8;
		if (status == Started)
			Sleep(10);
	}
	HRESULT error = S_OK;
	result = IAsyncInfo_get_ErrorCode(info, &error);
	IAsyncInfo_Release(info);
	if (status == (FAILED(expected) ? Error : Completed) && SUCCEEDED(result) && error == expected)
		return 0;
	report_status(FAILED(result) ? result : error);
	return 9;
}

#ifdef MSIX_FULL_TRUST
#define FAMILY L"Raven.MsixTest_gh7ecn69rvjyc"
#ifdef _WIN64
#define ARCH L"x64"
#else
#define ARCH L"x86"
#endif
#define FULL_NAME L"Raven.MsixTest_1.2.3.4_" ARCH L"__gh7ecn69rvjyc"

/* The signature file of a package on its own, as the installers of Autodesk's programs check it: its signer is not a trusted one. */
static LONG verify_message(BYTE *bytes, DWORD size, const GUID *kind)
{
	static GUID action = {0x00aac56b, 0xcd44, 0x11d0, {0x8c, 0xc2, 0x00, 0xc0, 0x4f, 0xc2, 0x95, 0xee}};
	LONG (WINAPI *const verify)(HWND, GUID *, void *) = (void *)GetProcAddress(LoadLibraryW(L"wintrust.dll"), "WinVerifyTrust");
	WINTRUST_BLOB_INFO blob = {sizeof blob, *kind, L"app.p7x", 0, NULL, size, bytes};
	WINTRUST_DATA data = {sizeof data};
	data.dwUIChoice = WTD_UI_NONE;
	data.dwUnionChoice = WTD_CHOICE_BLOB;
	data.pBlob = &blob;
	return verify ? verify(NULL, &action, &data) : 1;
}

static int check_message(void)
{
	static const GUID package = {0x5598cff1, 0x68db, 0x4340, {0xb5, 0x7f, 0x1c, 0xac, 0xf8, 0x8c, 0x9a, 0x51}}, other = {1};
	static BYTE bytes[65536];
	WCHAR path[MAX_PATH];
	DWORD length = GetModuleFileNameW(NULL, path, ARRAYSIZE(path)), size = 0;
	while (length && path[length - 1] != L'\\')
		--length;
	lstrcpyW(path + length, L"app.p7x");
	const HANDLE file = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
	if (file == INVALID_HANDLE_VALUE || !ReadFile(file, bytes, sizeof bytes, &size, NULL) || size < 1000 || !CloseHandle(file))
		return 240;
	if (verify_message(bytes, size, &other) != TRUST_E_SUBJECT_FORM_UNKNOWN)
		return 241;
	if (verify_message(bytes, size, &package) != CERT_E_UNTRUSTEDROOT)
		return 242;
	/* One digest changed: they are not what the signer signed. */
	DWORD at = 0;
	while (at + 4 < size && (bytes[at] != 'A' || bytes[at + 1] != 'P' || bytes[at + 2] != 'P' || bytes[at + 3] != 'X'))
		++at;
	bytes[at + 20] ^= 1;
	if (verify_message(bytes, size, &package) != (LONG)0x80096004)
		return 243;
	bytes[0] = 0;
	return verify_message(bytes, size, &package) == TRUST_E_NOSIGNATURE ? 0 : 244;
}

static int check_package_path(void)
{
	typedef LONG (WINAPI *package_path)(PCWSTR, UINT32 *, PWSTR);
	const package_path query = (package_path)(void *)GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "GetPackagePathByFullName");
	if (!query)
		return 41;
	const WCHAR expected[] = L"C:\\Program Files\\WindowsApps\\" FULL_NAME;
	WCHAR found[ARRAYSIZE(expected)];
	UINT32 length = 0;
	if (query(FULL_NAME, &length, NULL) != ERROR_INSUFFICIENT_BUFFER || length != ARRAYSIZE(expected))
		return 42;
	--length;
	if (query(FULL_NAME, &length, found) != ERROR_INSUFFICIENT_BUFFER || length != ARRAYSIZE(expected))
		return 43;
	if (query(FULL_NAME, &length, found) != ERROR_SUCCESS || lstrcmpW(found, expected))
		return 44;
	if (query(L"raven.msixTEST_1.2.3.4_" ARCH L"__gh7ecn69rvjyc", &length, found) != ERROR_SUCCESS || lstrcmpW(found, expected))
		return 45;
	if (query(L"Raven.MsixTest_9.9.9.9_" ARCH L"__gh7ecn69rvjyc", &length, NULL) != ERROR_NOT_FOUND)
		return 46;
	if (query(FULL_NAME, NULL, NULL) != ERROR_INVALID_PARAMETER ||
		query(L"..\\Raven.MsixTest", &length, found) != ERROR_INVALID_PARAMETER)
		return 47;
	/* Where the system keeps an installed package's metadata, and its status, which is 0 for a package fit to run. */
	typedef LONG (WINAPI *package_status)(PCWSTR, PSID, ULONG *);
	HMODULE kernel = GetModuleHandleW(L"kernel32.dll");
	const package_path metadata = (package_path)(void *)GetProcAddress(kernel, "GetSystemMetadataPathForPackage");
	const package_status status_of = (package_status)(void *)GetProcAddress(kernel, "GetEffectivePackageStatusForUserSid");
	const WCHAR stored[] = L"C:\\ProgramData\\Microsoft\\Windows\\AppRepository\\Packages\\" FULL_NAME;
	WCHAR path[ARRAYSIZE(stored)];
	ULONG status = 1;
	length = ARRAYSIZE(path);
	if (!metadata || metadata(FULL_NAME, &length, path) != ERROR_SUCCESS || lstrcmpW(path, stored) ||
		metadata(L"Raven.MsixTest_9.9.9.9_" ARCH L"__gh7ecn69rvjyc", &length, path) != ERROR_NOT_FOUND)
		return 48;
	if (!status_of || status_of(FULL_NAME, NULL, &status) != ERROR_SUCCESS || status ||
		status_of(L"Raven.MsixTest_9.9.9.9_" ARCH L"__gh7ecn69rvjyc", NULL, &status) != ERROR_NOT_FOUND)
		return 49;
	return 0;
}

/* Opens the target; 0 when a program started and ended with the expected code. */
static int launch_expecting(const WCHAR *target, BOOL exists, DWORD expected)
{
	SHELLEXECUTEINFOW info = {sizeof(info)};
	info.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_FLAG_NO_UI;
	info.lpVerb = L"open";
	info.lpFile = target;
	info.nShow = SW_HIDE;
	if (!ShellExecuteExW(&info))
		return !exists && GetLastError() == ERROR_FILE_NOT_FOUND ? 0 : 21;
	if (!exists || !info.hProcess)
		return 22;
	DWORD code = 1;
	const BOOL finished = WaitForSingleObject(info.hProcess, 15000) == WAIT_OBJECT_0 && GetExitCodeProcess(info.hProcess, &code);
	CloseHandle(info.hProcess);
	return finished ? (code == expected ? 0 : (int)code + 30) : 23;
}

static int launch(const WCHAR *target, BOOL exists) { return launch_expecting(target, exists, 0); }
#endif

int raven_entry(void)
{
	if (FAILED(RoInitialize(RO_INIT_MULTITHREADED)))
		return 1;
	static const WCHAR name[] = L"Windows.Management.Deployment.PackageManager";
	HSTRING class_name = NULL;
	if (FAILED(WindowsCreateString(name, ARRAYSIZE(name) - 1, &class_name)))
		return 2;
	IInspectable *object = NULL;
	HRESULT result = RoActivateInstance(class_name, &object);
	WindowsDeleteString(class_name);
	package_manager *manager = NULL;
	if (FAILED(result) || FAILED(IInspectable_QueryInterface(object,
			&IID___x_ABI_CWindows_CManagement_CDeployment_CIPackageManager, (void **)&manager)))
		return 3;
	IInspectable_Release(object);
#ifdef MSIX_FULL_TRUST
	const WCHAR *line = GetCommandLineW();
	const int length = lstrlenW(line);
	/* dism /Online /Add-ProvisionedAppxPackage adds the package for every user: its app then starts. */
	if (length >= 6 && !lstrcmpW(line + length - 6, L"--dism")) {
		WCHAR command[2 * MAX_PATH] = L"dism.exe /Online /Add-ProvisionedAppxPackage /PackagePath:";
		const int prefix = lstrlenW(command);
		DWORD at = GetModuleFileNameW(NULL, command + prefix, MAX_PATH);
		while (at && command[prefix + at - 1] != L'\\')
			--at;
		/* With the framework it depends on, as a person adds a package with its dependencies. */
		lstrcpyW(command + prefix + at, L"app.msix /DependencyPackagePath:");
		const int folder = lstrlenW(command);
		lstrcpynW(command + folder, command + prefix, at + 1);
		lstrcpyW(command + folder + at, L"framework.msix");
		STARTUPINFOW startup = {sizeof(startup)};
		PROCESS_INFORMATION process;
		if (!at || !CreateProcessW(NULL, command, NULL, NULL, FALSE, 0, NULL, NULL, &startup, &process))
			return 80;
		DWORD code = 1;
		const BOOL finished = WaitForSingleObject(process.hProcess, 60000) == WAIT_OBJECT_0 && GetExitCodeProcess(process.hProcess, &code);
		CloseHandle(process.hThread);
		CloseHandle(process.hProcess);
		if (!finished || code)
			return 81;
		return launch(L"shell:AppsFolder\\" FAMILY L"!Main", TRUE);
	}
	if (length >= 11 && !lstrcmpW(line + length - 11, L"--untrusted")) {
		const int check = install(manager, L"app.msix", CERT_E_UNTRUSTEDROOT);
		return check ? check : launch(L"shell:AppsFolder\\" FAMILY L"!Main", FALSE);
	}
	int check = check_message();
	if (check)
		return check;
	check = install(manager, L"app-tampered.msix", TRUST_E_BAD_DIGEST);
	if (check)
		return 10 + check;
	check = launch(L"shell:AppsFolder\\" FAMILY L"!Main", FALSE);
	if (check)
		return check;
	/* Its signer has expired: only app.msix carries the timestamp that keeps the signature valid, as on Windows. */
	check = install(manager, L"app-expired.msix", CERT_E_EXPIRED);
	if (check)
		return 60 + check;
	check = install(manager, L"app.msix", S_OK);
	if (check)
		return check;
	/* A framework package has no application: it installs for the packages that depend on it, as on Windows. Its block map has the
	 * hashes of whole files, which must match them. */
	check = install(manager, L"framework-spoiled.msix", TRUST_E_BAD_DIGEST);
	if (check)
		return 90 + check;
	check = install(manager, L"framework.msix", S_OK);
	if (check)
		return 70 + check;
	check = launch(L"shell:AppsFolder\\" FAMILY L"!Missing", FALSE);
	if (check)
		return check;
	manager->lpVtbl->Release(manager);
	check = launch(L"shell:AppsFolder\\" FAMILY L"!Main", TRUE);
	if (check)
		return check;
	/* The package's app of the Windows Runtime runs its view in its core window, with the package's identity. */
	check = launch(L"shell:AppsFolder\\" FAMILY L"!View", TRUE);
	if (check)
		return 100 + check;
	/* Run again, it finds the settings the first run stored; its codes from 50 say so. */
	check = launch(L"shell:AppsFolder\\" FAMILY L"!View", TRUE);
	if (check)
		return 100 + check;
	/* An address of the protocol the view declares starts the view, which is given that address. */
	check = launch_expecting(L"raven-view-test:hello?from=client", TRUE, 99);
	return check ? 200 + check : check_package_path();
#else
	const int check = install(manager, L"appx-good.msix", TRUST_E_NOSIGNATURE);
	manager->lpVtbl->Release(manager);
	return check;
#endif
}
