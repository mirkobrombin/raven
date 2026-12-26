/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* The DirectX diagnostics as games read them: the tree of containers, by place, by name and by a path of names, and the adapter in it. */
#define COBJMACROS
#include <initguid.h>
#include <windows.h>
#include <ole2.h>
#include <dxdiag.h>

#define CHECK(condition) do { ++checks; if (!(condition)) return __LINE__; } while (0)

static int checks;

static int run(void)
{
	static const WCHAR *const texts[] = {L"szDescription", L"szDeviceName", L"szVendorId", L"szDeviceId", L"szDisplayMemoryEnglish", L"szDriverVersion"};
	DXDIAG_INIT_PARAMS parameters = {sizeof parameters, DXDIAG_DX9_SDK_VERSION, FALSE, NULL};
	IDxDiagProvider *provider;
	IDxDiagContainer *root, *displays, *display, *files, *file;
	WCHAR name[64];
	DWORD count = 0, index;
	VARIANT value;
	CoInitialize(NULL);
	CHECK(!CoCreateInstance(&CLSID_DxDiagProvider, NULL, CLSCTX_INPROC_SERVER, &IID_IDxDiagProvider, (void **)&provider));
	CHECK(IDxDiagProvider_GetRootContainer(provider, &root) == CO_E_NOTINITIALIZED && !root);
	parameters.dwDxDiagHeaderVersion = 0;
	CHECK(IDxDiagProvider_Initialize(provider, &parameters) == E_INVALIDARG);
	parameters.dwDxDiagHeaderVersion = DXDIAG_DX9_SDK_VERSION;
	CHECK(!IDxDiagProvider_Initialize(provider, &parameters) && !IDxDiagProvider_GetRootContainer(provider, &root));
	/* The tree outlives the provider that made it. */
	CHECK(!IDxDiagProvider_Release(provider));
	CHECK(!IDxDiagContainer_GetNumberOfChildContainers(root, &count) && count == 10);
	CHECK(!IDxDiagContainer_EnumChildContainerNames(root, 0, name, ARRAYSIZE(name)) && !lstrcmpW(name, L"DxDiag_SystemInfo"));
	CHECK(IDxDiagContainer_EnumChildContainerNames(root, 0, name, 4) == DXDIAG_E_INSUFFICIENT_BUFFER && !lstrcmpW(name, L"DxD"));
	CHECK(IDxDiagContainer_EnumChildContainerNames(root, 10, name, ARRAYSIZE(name)) == E_INVALIDARG);
	CHECK(!IDxDiagContainer_GetChildContainer(root, L"DxDiag_DisplayDevices", &displays) && !IDxDiagContainer_GetNumberOfChildContainers(displays, &count));
	if (count) {
		CHECK(!IDxDiagContainer_GetChildContainer(root, L"DxDiag_DisplayDevices.0", &display));
		for (index = 0; index < ARRAYSIZE(texts); ++index)
			CHECK(!IDxDiagContainer_GetProp(display, texts[index], &value) && value.vt == VT_BSTR && *value.bstrVal && !VariantClear(&value));
		CHECK(!IDxDiagContainer_GetProp(display, L"dwWidth", &value) && value.vt == VT_UI4 && value.ulVal);
		CHECK(!IDxDiagContainer_GetProp(display, L"b3DAccelerationEnabled", &value) && value.vt == VT_BOOL && value.boolVal);
		IDxDiagContainer_Release(display);
	}
	IDxDiagContainer_Release(displays);
	CHECK(IDxDiagContainer_GetChildContainer(root, L"DxDiag_DisplayDevices.none", &display) == E_INVALIDARG && !display);
	CHECK(!IDxDiagContainer_GetChildContainer(root, L"DxDiag_SystemInfo", &files));
	CHECK(!IDxDiagContainer_GetProp(files, L"dwDirectXVersionMajor", &value) && value.ulVal == 9);
	CHECK(!IDxDiagContainer_GetProp(files, L"ullPhysicalMemory", &value) && value.vt == VT_BSTR && lstrlenW(value.bstrVal) > 8 && !VariantClear(&value));
	CHECK(IDxDiagContainer_GetProp(files, L"nothing", &value) == E_INVALIDARG);
	CHECK(!IDxDiagContainer_GetNumberOfProps(files, &count) && count >= 34 && !IDxDiagContainer_EnumPropNames(files, 0, name, ARRAYSIZE(name)) &&
		!lstrcmpW(name, L"dwOSMajorVersion"));
	IDxDiagContainer_Release(files);
	CHECK(!IDxDiagContainer_GetChildContainer(root, L"DxDiag_DirectXFiles.0", &file) && !IDxDiagContainer_GetProp(file, L"szName", &value) &&
		!lstrcmpW(value.bstrVal, L"d3d8.dll") && !VariantClear(&value));
	/* A container holds the tree it is in. */
	IDxDiagContainer_Release(root);
	CHECK(!IDxDiagContainer_GetProp(file, L"szPath", &value) && value.vt == VT_BSTR && !VariantClear(&value));
	CHECK(!IDxDiagContainer_Release(file));
	return 0;
}

int raven_entry(void)
{
	char said[64];
	DWORD written;
	const int failed = run();
	wsprintfA(said, failed ? "FAIL at line %d\n" : "%d checks passed\n", failed ? failed : checks);
	WriteFile(GetStdHandle(STD_OUTPUT_HANDLE), said, (DWORD)lstrlenA(said), &written, NULL);
	ExitProcess(failed != 0);
}
