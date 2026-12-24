/* A film of one second, 64x48 at 10 pictures a second with mono sound, whose path is the last word of the command line, played by the
 * filter graph of quartz.dll in a window of this program, and the lists of filters that devenum.dll and the filter mapper keep. The exit
 * code is the line of the first check that failed. */
#define INITGUID
#define COBJMACROS
#define NO_DSHOW_STRSAFE
#include <windows.h>
#include <dshow.h>
#include <d3d9.h>
#include <vmr9.h>

#define CHECK(condition) do { if (!(condition)) return __LINE__; } while (0)

enum { TENTH = 1000000, TOLD = WM_APP + 7 };

DEFINE_GUID(CLSID_Nothing, 0x5a1b2c3d, 0x1111, 0x2222, 0x33, 0x33, 0x44, 0x44, 0x55, 0x55, 0x66, 0x66);

/* ---- lists ---- */

/* How many filters of a list have a class and a name; `wanted` counts the ones of one class. */
static int count_filters(IEnumMoniker *list, REFCLSID wanted, ULONG *all, ULONG *matching)
{
	IMoniker *one;
	*all = *matching = 0;
	while (IEnumMoniker_Next(list, 1, &one, NULL) == S_OK) {
		IPropertyBag *bag;
		VARIANT name, class;
		CLSID identity;
		CHECK(IMoniker_BindToStorage(one, NULL, NULL, &IID_IPropertyBag, (void **)&bag) == S_OK);
		VariantInit(&name);
		VariantInit(&class);
		CHECK(IPropertyBag_Read(bag, L"FriendlyName", &name, NULL) == S_OK && name.vt == VT_BSTR && SysStringLen(name.bstrVal));
		CHECK(IPropertyBag_Read(bag, L"CLSID", &class, NULL) == S_OK && CLSIDFromString(class.bstrVal, &identity) == S_OK);
		*matching += IsEqualGUID(&identity, wanted);
		++*all;
		VariantClear(&name);
		VariantClear(&class);
		IPropertyBag_Release(bag);
		IMoniker_Release(one);
	}
	return 0;
}

static int check_devices(void)
{
	ICreateDevEnum *devices;
	IEnumMoniker *list;
	IBindCtx *context;
	IMoniker *one, *same;
	IBaseFilter *filter;
	WCHAR *name;
	ULONG all, matching, used;
	int line;
	CHECK(CoCreateInstance(&CLSID_SystemDeviceEnum, NULL, CLSCTX_INPROC_SERVER, &IID_ICreateDevEnum, (void **)&devices) == S_OK);
	CHECK(ICreateDevEnum_CreateClassEnumerator(devices, &CLSID_VideoInputDeviceCategory, &list, 0) == S_FALSE && !list);
	CHECK(ICreateDevEnum_CreateClassEnumerator(devices, &CLSID_AudioRendererCategory, &list, 0) == S_OK);
	if ((line = count_filters(list, &CLSID_DSoundRender, &all, &matching)))
		return line;
	CHECK(all >= 1 && matching == 1);
	CHECK(IEnumMoniker_Reset(list) == S_OK && IEnumMoniker_Next(list, 1, &one, NULL) == S_OK);
	CHECK(IMoniker_GetDisplayName(one, NULL, NULL, &name) == S_OK);
	CHECK(CreateBindCtx(0, &context) == S_OK && MkParseDisplayName(context, name, &used, &same) == S_OK && used == (ULONG)lstrlenW(name));
	CHECK(IMoniker_IsEqual(one, same) == S_OK);
	CHECK(IMoniker_BindToObject(same, NULL, NULL, &IID_IBaseFilter, (void **)&filter) == S_OK);
	IBaseFilter_Release(filter);
	CoTaskMemFree(name);
	IBindCtx_Release(context);
	IMoniker_Release(same);
	IMoniker_Release(one);
	IEnumMoniker_Release(list);
	CHECK(ICreateDevEnum_Release(devices) == 0);
	return 0;
}
