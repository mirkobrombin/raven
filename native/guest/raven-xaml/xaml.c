/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Windows.UI.Xaml.dll: UWP's XAML framework, as microsoft-ui-xaml's objects seen through faces.
 *
 * - A class of Windows.UI.Xaml is microsoft-ui-xaml's of the same name in Microsoft.UI.Xaml: its activation factory is microsoft-ui-xaml's
 *   own, from Microsoft.ui.xaml.dll or, for the controls it keeps apart, Microsoft.UI.Xaml.Controls.dll, both in the system directory's
 *   raven-xaml folder: apps of WinUI 3 that bring their own microsoft-ui-xaml keep loading theirs.
 * - microsoft-ui-xaml asks RavenInterfaceFace for the interfaces its objects do not know (Raven's patch to its QueryInterface), and so
 *   answers Windows.UI.Xaml's with faces. */
#include "face.h"
#include <winstring.h>

typedef HRESULT (WINAPI *factory_getter)(HSTRING name, void **factory);

static factory_getter getter_of(const WCHAR *library)
{
	static const WCHAR folder[] = L"\\raven-xaml\\";
	WCHAR path[MAX_PATH];
	const UINT length = GetSystemDirectoryW(path, MAX_PATH);
	if (!length || length + ARRAYSIZE(folder) + lstrlenW(library) >= MAX_PATH)
		return NULL;
	lstrcpyW(path + length, folder);
	lstrcatW(path, library);
	const HMODULE module = LoadLibraryW(path);
	return module ? (factory_getter)GetProcAddress(module, "DllGetActivationFactory") : NULL;
}

__declspec(dllexport) HRESULT WINAPI RavenInterfaceFace(IUnknown *owner, REFIID iid, void **out)
{
	if (!out)
		return E_POINTER;
	return face_make(owner, iid, TRUE, out);
}

HRESULT xaml_factory(const WCHAR *name, UINT32 length, void **factory)
{
	static const WCHAR *const libraries[] = {L"Microsoft.ui.xaml.dll", L"Microsoft.UI.Xaml.Controls.dll"};
	HSTRING held = NULL;
	*factory = NULL;
	HRESULT result = WindowsCreateString(name, length, &held);
	if (FAILED(result))
		return result;
	result = CLASS_E_CLASSNOTAVAILABLE;
	for (unsigned index = 0; index < ARRAYSIZE(libraries) && FAILED(result); ++index) {
		const factory_getter getter = getter_of(libraries[index]);
		result = getter ? getter(held, factory) : CLASS_E_CLASSNOTAVAILABLE;
	}
	WindowsDeleteString(held);
	return result;
}

__declspec(dllexport) HRESULT WINAPI DllGetActivationFactory(HSTRING name, void **factory)
{
	static const WCHAR windows[] = L"Windows.UI.Xaml", microsoft[] = L"Microsoft.UI.Xaml";
	UINT32 length = 0;
	const WCHAR *text = WindowsGetStringRawBuffer(name, &length);
	const UINT32 prefix = ARRAYSIZE(windows) - 1, renamed_prefix = ARRAYSIZE(microsoft) - 1;
	if (!factory)
		return E_POINTER;
	*factory = NULL;
	if (length <= prefix || memcmp(text, windows, prefix * sizeof(WCHAR)) || text[prefix] != L'.' ||
		renamed_prefix + length - prefix >= MAX_PATH)
		return CLASS_E_CLASSNOTAVAILABLE;
	WCHAR renamed[MAX_PATH];
	memcpy(renamed, microsoft, renamed_prefix * sizeof(WCHAR));
	memcpy(renamed + renamed_prefix, text + prefix, (length - prefix) * sizeof(WCHAR));
	return xaml_factory(renamed, renamed_prefix + length - prefix, factory);
}

__declspec(dllexport) HRESULT WINAPI DllCanUnloadNow(void)
{
	return S_FALSE;
}

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, void *reserved)
{
	if (reason == DLL_PROCESS_ATTACH)
		DisableThreadLibraryCalls(instance);
	return TRUE;
}
