/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Raven shell component: Windows Runtime classes declared in the active manifest or registered in the machine registry.
 *
 * A class is looked up under HKEY_LOCAL_MACHINE\SOFTWARE\Microsoft\WindowsRuntime\ActivatableClassId\<class>, whose DllPath value names
 * the library that serves it; the library is loaded and its DllGetActivationFactory asked for the factory of the class. */
#define CINTERFACE
#define COBJMACROS
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <roapi.h>
#include <winstring.h>
#include <activation.h>

typedef HRESULT (WINAPI *factory_function)(HSTRING, IActivationFactory **);

static const IID activation_factory = {0x00000035, 0x0000, 0x0000, {0xc0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x46}};

/* A line in Raven's trace, when Raven traces. */
void shell_trace(const char *line)
{
	static void (WINAPI *raven_trace)(const char *);
	static BOOL looked;
	if (!looked) {
		raven_trace = (void (WINAPI *)(const char *))GetProcAddress(LoadLibraryW(L"ravenhost.dll"), "RavenTrace");
		looked = TRUE;
	}
	if (raven_trace)
		raven_trace(line);
}

/* A class nobody registered is named in Raven's trace, so the classes a program misses can be found. */
static void trace_unregistered(HSTRING name)
{
	char line[200] = "winrt: no class ";
	size_t at = 16;
	UINT32 length = 0;
	const WCHAR *text = WindowsGetStringRawBuffer(name, &length);
	for (UINT32 index = 0; index < length && at < ARRAYSIZE(line) - 1; ++index)
		line[at++] = text[index] < 0x80 ? (char)text[index] : '?';
	line[at] = 0;
	shell_trace(line);
}

/* The library registered for a class, with environment variables expanded; FALSE when the class is not registered. */
static BOOL class_library(HSTRING name, WCHAR *library, DWORD capacity)
{
	static const WCHAR root[] = L"SOFTWARE\\Microsoft\\WindowsRuntime\\ActivatableClassId\\";
	WCHAR key[MAX_PATH], raw[MAX_PATH];
	UINT32 length = 0;
	const WCHAR *text = WindowsGetStringRawBuffer(name, &length);
	if (!length || length >= MAX_PATH - ARRAYSIZE(root))
		return FALSE;
	lstrcpyW(key, root);
	lstrcpynW(key + ARRAYSIZE(root) - 1, text, (int)length + 1);
	DWORD type = 0, size = sizeof raw;
	if (RegGetValueW(HKEY_LOCAL_MACHINE, key, L"DllPath", RRF_RT_REG_SZ | RRF_RT_REG_EXPAND_SZ | RRF_NOEXPAND, &type, raw, &size))
		return FALSE;
	if (type == REG_EXPAND_SZ)
		return ExpandEnvironmentStringsW(raw, library, capacity) != 0;
	lstrcpynW(library, raw, (int)capacity);
	return TRUE;
}

HRESULT WINAPI RoGetActivationFactory(HSTRING name, REFIID iid, void **out)
{
	WCHAR library[MAX_PATH];
	IActivationFactory *factory;
	if (!out)
		return E_INVALIDARG;
	*out = NULL;
	if (!name)
		return E_INVALIDARG;
	UINT32 length = 0;
	const WCHAR *text = WindowsGetStringRawBuffer(name, &length);
	if (!length || length >= 512 || (UINT32)lstrlenW(text) != length)
		return E_INVALIDARG;
	typedef UINT32 (WINAPI *manifest_library)(const WCHAR *, WCHAR *, UINT32);
	HMODULE host = GetModuleHandleW(L"ravenhost.dll");
	if (!host)
		host = LoadLibraryW(L"ravenhost.dll");
	manifest_library local = host ? (manifest_library)GetProcAddress(host, "RavenWinRTClassLibrary") : NULL;
	const UINT32 count = local ? local(text, library, ARRAYSIZE(library)) : 0;
	if (count > ARRAYSIZE(library))
		return CO_E_DLLNOTFOUND;
	if (!count && !class_library(name, library, MAX_PATH)) {
		trace_unregistered(name);
		return REGDB_E_CLASSNOTREG;
	}
	/* The library stays loaded for the objects it makes, as the runtime keeps it until the apartment ends. */
	HMODULE module = LoadLibraryExW(library, NULL, LOAD_WITH_ALTERED_SEARCH_PATH);
	if (!module) {
		WCHAR line[MAX_PATH + 64] = L"winrt: ";
		const DWORD error = GetLastError();
		lstrcatW(line, library);
		lstrcatW(line, L" did not load, error ");
		WCHAR digits[12], *at = digits + ARRAYSIZE(digits) - 1;
		*at = 0;
		DWORD value = error;
		do
			*--at = (WCHAR)(L'0' + value % 10);
		while (value /= 10);
		lstrcatW(line, at);
		lstrcatW(line, L"\n");
		OutputDebugStringW(line);
		return CO_E_DLLNOTFOUND;
	}
	factory_function get = (factory_function)GetProcAddress(module, "DllGetActivationFactory");
	if (!get) {
		/* The library registered and the file the loader gave for it, which differ when a module of that name was already in place. */
		char line[2 * MAX_PATH + 64] = "winrt: no DllGetActivationFactory in ";
		WCHAR loaded[MAX_PATH];
		size_t at = lstrlenA(line);
		const DWORD length = GetModuleFileNameW(module, loaded, MAX_PATH);
		for (const WCHAR *from = library; *from && at < MAX_PATH + 40; ++from)
			line[at++] = *from < 0x80 ? (char)*from : '?';
		for (const char *joint = " loaded as "; *joint; ++joint)
			line[at++] = *joint;
		for (DWORD index = 0; index < length && at < ARRAYSIZE(line) - 2; ++index)
			line[at++] = loaded[index] < 0x80 ? (char)loaded[index] : '?';
		line[at++] = '\n';
		line[at] = 0;
		OutputDebugStringA(line);
		return CO_E_ERRORINDLL;
	}
	HRESULT result = get(name, &factory);
	if (FAILED(result))
		return result;
	result = IActivationFactory_QueryInterface(factory, iid, out);
	IActivationFactory_Release(factory);
	return result;
}

HRESULT WINAPI RoActivateInstance(HSTRING name, IInspectable **out)
{
	IActivationFactory *factory;
	if (!out)
		return E_INVALIDARG;
	*out = NULL;
	HRESULT result = RoGetActivationFactory(name, &activation_factory, (void **)&factory);
	if (FAILED(result))
		return result;
	result = IActivationFactory_ActivateInstance(factory, out);
	IActivationFactory_Release(factory);
	return result;
}

/* The fail fast of the Windows Runtime: the process ends at once with a stowed exception, STATUS_STOWED_EXCEPTION with the stowed
 * errors as its parameters, which a crash report reads the error from. The record of one error is laid out as winnt.h has it. */
typedef struct
{
	ULONG size, signature;
	HRESULT result;
	ULONG form_and_thread;
	void *address;
	ULONG word_size, words;
	void *trace;
} stowed_error;

#define STOWED_EXCEPTION 0xc000027bU
#define STOWED_FORM_TEXT 2

void WINAPI RoFailFastWithErrorContextInternal2(HRESULT error, ULONG count, void *errors)
{
	stowed_error own = {sizeof own, 0x53453031, error, (GetCurrentThreadId() << 2) | STOWED_FORM_TEXT};
	void *list[1] = {&own};
	EXCEPTION_RECORD record = {STOWED_EXCEPTION, EXCEPTION_NONCONTINUABLE};
	record.NumberParameters = 2;
	record.ExceptionInformation[0] = (ULONG_PTR)(count && errors ? errors : list);
	record.ExceptionInformation[1] = count && errors ? count : 1;
	RaiseFailFastException(&record, NULL, 0);
}

void WINAPI RoFailFastWithErrorContext(HRESULT error)
{
	RoFailFastWithErrorContextInternal2(error, 0, NULL);
}
