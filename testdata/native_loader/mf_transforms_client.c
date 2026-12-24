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

static int check_machine(void)
{
	WCHAR name[] = L"A decoder", *told;
	MFT_REGISTER_TYPE_INFO *inputs, *outputs;
	IMFAttributes *attributes, *kept;
	IMFActivate *found;
	UINT32 input_count, output_count, count, value = 0;
	CLSID *classes, id;
	GUID category;
	CHECK(MFTGetInfo(own_class, &told, NULL, NULL, NULL, NULL, NULL) != S_OK);
	CHECK(MFTRegister(own_class, own_category, NULL, 0, 0, NULL, 0, NULL, NULL) == E_INVALIDARG);
	CHECK(MFTRegister(own_class, own_category, name, 0, 1, NULL, 0, NULL, NULL) == E_INVALIDARG);
	CHECK(MFCreateAttributes(&attributes, 1) == S_OK && IMFAttributes_SetUINT32(attributes, &own_mark, 7) == S_OK);
	CHECK(MFTRegister(own_class, own_category, name, 0, 1, &coded, 1, &raw, attributes) == S_OK);
	CHECK(MFTGetInfo(own_class, &told, &inputs, &input_count, &outputs, &output_count, &kept) == S_OK);
	CHECK(!lstrcmpW(told, name) && input_count == 1 && output_count == 1 && !memcmp(inputs, &coded, sizeof coded) && !memcmp(outputs, &raw, sizeof raw));
	CHECK(IMFAttributes_GetUINT32(kept, &own_mark, &value) == S_OK && value == 7);
	IMFAttributes_Release(kept);
	CoTaskMemFree(told);
	CoTaskMemFree(inputs);
	CoTaskMemFree(outputs);

	CHECK(count_of(0, NULL, NULL, NULL) == 1 && count_of(MFT_ENUM_FLAG_ALL, &coded, &raw, NULL) == 1);
	CHECK(count_of(0, &raw, NULL, NULL) == 0 && count_of(0, NULL, &coded, NULL) == 0);
	CHECK(count_of(MFT_ENUM_FLAG_ASYNCMFT, NULL, NULL, NULL) == 0 && count_of(MFT_ENUM_FLAG_HARDWARE, NULL, NULL, NULL) == 0);
	CHECK(count_of(MFT_ENUM_FLAG_SYNCMFT, &coded, NULL, &found) == 1);
	CHECK(IMFActivate_GetGUID(found, &MFT_TRANSFORM_CLSID_Attribute, &id) == S_OK && IsEqualGUID(&id, &own_class));
	CHECK(IMFActivate_GetGUID(found, &MF_TRANSFORM_CATEGORY_Attribute, &category) == S_OK && IsEqualGUID(&category, &own_category));
	CHECK(IMFActivate_GetAllocatedString(found, &MFT_FRIENDLY_NAME_Attribute, &told, &count) == S_OK && !lstrcmpW(told, name));
	CoTaskMemFree(told);
	CHECK(IMFActivate_GetBlobSize(found, &MFT_INPUT_TYPES_Attributes, &count) == S_OK && count == sizeof coded);
	CHECK(IMFActivate_GetUINT32(found, &own_mark, &value) == S_OK && value == 7);
	IMFActivate_Release(found);

	CHECK(MFTEnum(own_category, 0, &coded, NULL, attributes, &classes, &count) == S_OK && count == 1 && IsEqualGUID(&classes[0], &own_class));
	CoTaskMemFree(classes);
	CHECK(IMFAttributes_SetUINT32(attributes, &own_mark, 8) == S_OK);
	CHECK(MFTEnum(own_category, 0, NULL, NULL, attributes, &classes, &count) == S_OK && !count && !classes);
	IMFAttributes_Release(attributes);

	/* Registered anew, nothing of the old one stays; one with a restriction must be asked for. */
	CHECK(MFTRegister(own_class, own_category, name, MFT_ENUM_FLAG_ASYNCMFT | MFT_ENUM_FLAG_FIELDOFUSE, 0, NULL, 1, &raw, NULL) == S_OK);
	CHECK(count_of(0, NULL, NULL, NULL) == 0 && count_of(MFT_ENUM_FLAG_ASYNCMFT, NULL, NULL, NULL) == 0);
	CHECK(count_of(MFT_ENUM_FLAG_ASYNCMFT | MFT_ENUM_FLAG_FIELDOFUSE, NULL, NULL, NULL) == 1);
	CHECK(count_of(MFT_ENUM_FLAG_ALL, &coded, NULL, NULL) == 0);
	CHECK(MFTUnregister(own_class) == S_OK && count_of(MFT_ENUM_FLAG_ALL, NULL, NULL, NULL) == 0);
	return 0;
}

static int check_process(void)
{
	IMFActivate *found;
	IMFTransform *transform, *again;
	CHECK(MFTRegisterLocal(NULL, &own_category, L"mine", 0, 0, NULL, 0, NULL) == E_INVALIDARG);
	CHECK(MFTRegisterLocal(&factory, &own_category, L"mine", 0, 1, &coded, 1, &raw) == S_OK);
	CHECK(count_of(MFT_ENUM_FLAG_SYNCMFT, NULL, NULL, NULL) == 0);
	CHECK(count_of(MFT_ENUM_FLAG_SYNCMFT | MFT_ENUM_FLAG_LOCALMFT, &coded, &raw, NULL) == 1 && count_of(0, &coded, NULL, &found) == 1);
	CHECK(IMFActivate_ActivateObject(found, &IID_IMFTransform, (void **)&transform) == S_OK && made == 1);
	CHECK(IMFActivate_ActivateObject(found, &IID_IMFTransform, (void **)&again) == S_OK && made == 1 && again == transform);
	IMFTransform_Release(again);
	IMFTransform_Release(transform);
	CHECK(IMFActivate_ShutdownObject(found) == S_OK);
	CHECK(MFTUnregisterLocal(&factory) == S_OK && MFTUnregisterLocal(&factory) == HRESULT_FROM_WIN32(ERROR_NOT_FOUND));
	IMFActivate_Release(found);
	CHECK(factory_references == 1);
	CHECK(MFTRegisterLocalByCLSID(&resampler, &own_category, L"by class", 0, 0, NULL, 0, NULL) == S_OK);
	CHECK(count_of(0, NULL, NULL, &found) == 1);
	CHECK(IMFActivate_ActivateObject(found, &IID_IMFTransform, (void **)&transform) == S_OK && made == 1);
	IMFTransform_Release(transform);
	IMFActivate_Release(found);
	CHECK(MFTUnregisterLocalByCLSID(own_class) == HRESULT_FROM_WIN32(ERROR_NOT_FOUND) && MFTUnregisterLocal(NULL) == S_OK);
	CHECK(count_of(0, NULL, NULL, NULL) == 0);
	return 0;
}

/* The resampler is there from the start, among the audio effects. */
static int check_resampler(void)
{
	MFT_REGISTER_TYPE_INFO sound = {MFMediaType_Audio, MFAudioFormat_Float};
	IMFActivate **list;
	UINT32 count, index, seen = 0;
	CLSID id;
	CHECK(MFTEnumEx(MFT_CATEGORY_AUDIO_EFFECT, 0, &sound, &sound, &list, &count) == S_OK && count);
	for (index = 0; index < count; ++index) {
		seen += IMFActivate_GetGUID(list[index], &MFT_TRANSFORM_CLSID_Attribute, &id) == S_OK && IsEqualGUID(&id, &resampler);
		IMFActivate_Release(list[index]);
	}
	CoTaskMemFree(list);
	CHECK(seen == 1);
	return 0;
}

int raven_entry(void)
{
	int failed;
	coded.guidMajorType = raw.guidMajorType = MFMediaType_Video;
	coded.guidSubtype = MFVideoFormat_H264;
	raw.guidSubtype = MFVideoFormat_NV12;
	CHECK(SUCCEEDED(CoInitializeEx(NULL, COINIT_MULTITHREADED)) && MFStartup(MF_VERSION, MFSTARTUP_FULL) == S_OK);
	MFTUnregister(own_class);
	if ((failed = check_machine()) || (failed = check_process()) || (failed = check_resampler()))
		return failed;
	CHECK(MFShutdown() == S_OK);
	return 0;
}
