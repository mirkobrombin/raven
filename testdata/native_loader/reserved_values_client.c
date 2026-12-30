// UI Automation's two reserved values are objects of the process: the same one at each call, a different one for each value. A program
// that loads the library late gets them too, as the .NET Framework does before it shows a window. Returns 0, or the line that failed.
#define COBJMACROS
#include <initguid.h>
#include <windows.h>
#include <objbase.h>

typedef HRESULT (WINAPI *reserved_value)(IUnknown **value);

int raven_entry(void)
{
	const HMODULE library = LoadLibraryW(L"uiautomationcore.dll");
	if (!library)
		return __LINE__;
	const reserved_value mixed = (reserved_value)(void *)GetProcAddress(library, "UiaGetReservedMixedAttributeValue");
	const reserved_value unsupported = (reserved_value)(void *)GetProcAddress(library, "UiaGetReservedNotSupportedValue");
	if (!mixed || !unsupported)
		return __LINE__;
	IUnknown *first = NULL, *again = NULL, *other = NULL, *same = NULL;
	if (mixed(&first) != S_OK || !first || mixed(&again) != S_OK || again != first)
		return __LINE__;
	if (unsupported(&other) != S_OK || !other || other == first)
		return __LINE__;
	if (IUnknown_QueryInterface(first, &IID_IUnknown, (void **)&same) != S_OK || same != first)
		return __LINE__;
	IUnknown_Release(same);
	return mixed(NULL) == E_INVALIDARG ? 0 : __LINE__;
}
