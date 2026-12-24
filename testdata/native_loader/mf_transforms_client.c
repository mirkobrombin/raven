/* The transforms a program registers with Media Foundation: for the machine, where another program finds them by category and type, and
 * for itself, from a class factory, which an enumeration makes them with. The exit code is the line of the first check that failed. */
#define INITGUID
#define COBJMACROS
#include <windows.h>
#include <mfapi.h>
#include <mferror.h>
#include <mfidl.h>
#include <mftransform.h>

#define CHECK(condition) do { if (!(condition)) return __LINE__; } while (0)

DEFINE_GUID(own_class, 0x6a1f3c52, 0x0b7d, 0x4e19, 0x9c, 0x44, 0x21, 0x5e, 0x90, 0x3d, 0x7a, 0x18);
DEFINE_GUID(own_category, 0x2d90c7e1, 0x5533, 0x4a80, 0xb1, 0x0e, 0x7c, 0x42, 0x66, 0x91, 0xd8, 0x05);
DEFINE_GUID(own_mark, 0x91b2e7aa, 0x3c4d, 0x4f10, 0x8a, 0x6b, 0x55, 0x01, 0x9e, 0x2c, 0x70, 0xf3);
DEFINE_GUID(resampler, 0xf447b69e, 0x1884, 0x4a7e, 0x80, 0x55, 0x34, 0x6f, 0x74, 0xd6, 0xed, 0xb3);

static MFT_REGISTER_TYPE_INFO coded, raw;
static LONG made, factory_references = 1;

/* A factory that makes the resampler, and counts. */
static HRESULT WINAPI query(IClassFactory *self, REFIID iid, void **out)
{
	*out = IsEqualGUID(iid, &IID_IUnknown) || IsEqualGUID(iid, &IID_IClassFactory) ? self : NULL;
	if (*out)
		IClassFactory_AddRef(self);
	return *out ? S_OK : E_NOINTERFACE;
}

static ULONG WINAPI reference(IClassFactory *self) { return (ULONG)InterlockedIncrement(&factory_references); }
static ULONG WINAPI release(IClassFactory *self) { return (ULONG)InterlockedDecrement(&factory_references); }

static HRESULT WINAPI create(IClassFactory *self, IUnknown *outer, REFIID iid, void **out)
{
	++made;
	return CoCreateInstance(&resampler, outer, CLSCTX_INPROC_SERVER, iid, out);
}

static HRESULT WINAPI lock(IClassFactory *self, WINBOOL held) { return S_OK; }
static IClassFactoryVtbl table = {query, reference, release, create, lock};
static IClassFactory factory = {&table};

static UINT32 count_of(UINT32 flags, const MFT_REGISTER_TYPE_INFO *input, const MFT_REGISTER_TYPE_INFO *output, IMFActivate **first)
{
	IMFActivate **list = NULL;
	UINT32 count = 0, index;
	if (first)
		*first = NULL;
	if (MFTEnumEx(own_category, flags, input, output, &list, &count) != S_OK || !count != !list)
		return 1000;
	for (index = 0; index < count; ++index)
		if (first && !index)
			*first = list[index];
		else
			IMFActivate_Release(list[index]);
	CoTaskMemFree(list);
	return count;
}
