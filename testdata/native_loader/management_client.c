/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 *
 * The parts of management instrumentation that programs drive: methods that start and end a process, the registry provider, the ties between
 * a drive and its partition, events, and what the system tells of a process. The program starts itself again as the process it manages. The
 * exit status is the line that failed. */
#define CINTERFACE
#define COBJMACROS
#include <windows.h>
#include <winternl.h>
#include <psapi.h>
#include <wbemcli.h>

#define CHECK(condition) do { if (!(condition)) ExitProcess(__LINE__); } while (0)

static const CLSID locator_class = {0x4590f811, 0x1d3a, 0x11d0, {0x89, 0x1f, 0x00, 0xaa, 0x00, 0x4b, 0x2e, 0x24}};
static const IID locator_iid = {0xdc12a687, 0x737f, 0x11cf, {0x88, 0x4d, 0x00, 0xaa, 0x00, 0x4b, 0x2e, 0x24}};

static IWbemServices *space(const WCHAR *name)
{
	IWbemLocator *locator = NULL;
	IWbemServices *made = NULL;
	const BSTR path = SysAllocString(name);
	CHECK(!CoCreateInstance(&locator_class, NULL, CLSCTX_INPROC_SERVER, &locator_iid, (void **)&locator));
	CHECK(!IWbemLocator_ConnectServer(locator, path, NULL, NULL, NULL, 0, NULL, NULL, &made) && made);
	SysFreeString(path);
	IWbemLocator_Release(locator);
	return made;
}

static IWbemClassObject *get(IWbemServices *services, const WCHAR *path)
{
	IWbemClassObject *made = NULL;
	const BSTR name = SysAllocString(path);
	IWbemServices_GetObject(services, name, 0, NULL, &made, NULL);
	SysFreeString(name);
	return made;
}

static IWbemClassObject *first(IWbemServices *services, const WCHAR *statement, ULONG *total)
{
	IEnumWbemClassObject *found = NULL;
	IWbemClassObject *one = NULL, *more;
	ULONG count = 0;
	const BSTR language = SysAllocString(L"WQL"), text = SysAllocString(statement);
	*total = 0;
	if (!IWbemServices_ExecQuery(services, language, text, WBEM_FLAG_FORWARD_ONLY | WBEM_FLAG_RETURN_IMMEDIATELY, NULL, &found) && found) {
		while (!IEnumWbemClassObject_Next(found, WBEM_INFINITE, 1, &more, &count) && count == 1) {
			if ((*total)++)
				IWbemClassObject_Release(more);
			else
				one = more;
		}
		IEnumWbemClassObject_Release(found);
	}
	SysFreeString(language);
	SysFreeString(text);
	return one;
}

static LONG number(IWbemClassObject *from, const WCHAR *name)
{
	VARIANT value;
	CHECK(!IWbemClassObject_Get(from, name, 0, &value, NULL, NULL) && V_VT(&value) == VT_I4);
	return V_I4(&value);
}

static BOOL says(IWbemClassObject *from, const WCHAR *name, const WCHAR *wanted)
{
	VARIANT value;
	BOOL same;
	if (IWbemClassObject_Get(from, name, 0, &value, NULL, NULL) || V_VT(&value) != VT_BSTR)
		return FALSE;
	same = !lstrcmpiW(V_BSTR(&value), wanted);
	VariantClear(&value);
	return same;
}

/* An empty set of the parameters a method takes. */
static IWbemClassObject *parameters(IWbemServices *services, const WCHAR *class_name, const WCHAR *method)
{
	IWbemClassObject *of = get(services, class_name), *takes = NULL, *made = NULL;
	CHECK(of && !IWbemClassObject_GetMethod(of, method, 0, &takes, NULL) && takes && !IWbemClassObject_SpawnInstance(takes, 0, &made));
	IWbemClassObject_Release(takes);
	IWbemClassObject_Release(of);
	return made;
}

static void put_text(IWbemClassObject *into, const WCHAR *name, const WCHAR *text)
{
	VARIANT value;
	V_VT(&value) = VT_BSTR;
	V_BSTR(&value) = SysAllocString(text);
	CHECK(!IWbemClassObject_Put(into, name, 0, &value, 0));
	VariantClear(&value);
}
