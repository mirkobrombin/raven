/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 *
 * A recording as programs that capture make it: pictures packed by the filter that stands for an installed codec, in an AVI file longer than
 * the first index can hold. The exit code names the first check that failed. */
#define INITGUID
#define COBJMACROS
#define NO_DSHOW_STRSAFE
#include <windows.h>
#include <cguid.h>
#include <dshow.h>
#include <vfw.h>

enum { WIDTH = 64, HEIGHT = 48, FRAMES = 20, FRAME_TIME = 400000 };

/* ---- a pin that hands on what the test makes, which its filter owns ---- */

static const AM_MEDIA_TYPE *given_type;
static IBaseFilter *owner;

static HRESULT WINAPI pin_query(IPin *self, REFIID iid, void **out)
{
	*out = IsEqualGUID(iid, &IID_IUnknown) || IsEqualGUID(iid, &IID_IPin) ? self : NULL;
	return *out ? S_OK : E_NOINTERFACE;
}
static ULONG WINAPI pin_count(IPin *self) { return (void)self, 2; }
static HRESULT WINAPI pin_connect(IPin *self, IPin *peer, const AM_MEDIA_TYPE *type) { return (void)self, (void)peer, (void)type, E_NOTIMPL; }
static HRESULT WINAPI pin_plain(IPin *self) { return (void)self, S_OK; }
static HRESULT WINAPI pin_peer(IPin *self, IPin **out) { return (void)self, *out = NULL, VFW_E_NOT_CONNECTED; }
static HRESULT WINAPI pin_type(IPin *self, AM_MEDIA_TYPE *out)
{
	(void)self;
	*out = *given_type;
	if ((out->pbFormat = CoTaskMemAlloc(given_type->cbFormat)))
		memcpy(out->pbFormat, given_type->pbFormat, given_type->cbFormat);
	return S_OK;
}
static HRESULT WINAPI pin_info(IPin *self, PIN_INFO *out)
{
	(void)self;
	ZeroMemory(out, sizeof *out);
	out->dir = PINDIR_OUTPUT;
	out->pFilter = owner;
	IBaseFilter_AddRef(owner);
	return S_OK;
}
static HRESULT WINAPI pin_direction(IPin *self, PIN_DIRECTION *out) { return (void)self, *out = PINDIR_OUTPUT, S_OK; }
static HRESULT WINAPI pin_id(IPin *self, LPWSTR *out) { return (void)self, *out = NULL, E_NOTIMPL; }
static HRESULT WINAPI pin_accepts(IPin *self, const AM_MEDIA_TYPE *type) { return (void)self, (void)type, S_OK; }
static HRESULT WINAPI pin_types(IPin *self, IEnumMediaTypes **out) { return (void)self, *out = NULL, E_NOTIMPL; }
static HRESULT WINAPI pin_inside(IPin *self, IPin **pins, ULONG *count) { return (void)self, (void)pins, (void)count, E_NOTIMPL; }
static HRESULT WINAPI pin_segment(IPin *self, REFERENCE_TIME start, REFERENCE_TIME stop, double rate) { return (void)self, (void)start, (void)stop, (void)rate, S_OK; }
static IPinVtbl source_table = {pin_query, pin_count, pin_count, pin_connect, pin_connect, pin_plain, pin_peer, pin_type, pin_info, pin_direction, pin_id,
	pin_accepts, pin_types, pin_inside, pin_plain, pin_plain, pin_plain, pin_segment};
static IPin source = {&source_table};

/* ---- filters ---- */

static IPin *pin_of(IBaseFilter *filter, PIN_DIRECTION wanted)
{
	IEnumPins *pins;
	IPin *pin;
	if (FAILED(IBaseFilter_EnumPins(filter, &pins)))
		return NULL;
	while (IEnumPins_Next(pins, 1, &pin, NULL) == S_OK) {
		PIN_DIRECTION direction;
		IPin_QueryDirection(pin, &direction);
		if (direction == wanted) {
			IEnumPins_Release(pins);
			return pin;
		}
		IPin_Release(pin);
	}
	IEnumPins_Release(pins);
	return NULL;
}

static BOOL join(IBaseFilter *from, IBaseFilter *to)
{
	IPin *const out = pin_of(from, PINDIR_OUTPUT), *const in = pin_of(to, PINDIR_INPUT);
	const BOOL joined = out && in && SUCCEEDED(IPin_Connect(out, in, NULL));
	if (out)
		IPin_Release(out);
	if (in)
		IPin_Release(in);
	return joined;
}

static AM_MEDIA_TYPE picture_type(VIDEOINFOHEADER *video, LONG width, LONG height)
{
	ZeroMemory(video, sizeof *video);
	video->AvgTimePerFrame = FRAME_TIME;
	video->bmiHeader = (BITMAPINFOHEADER){sizeof(BITMAPINFOHEADER), width, height, 1, 24, BI_RGB, (DWORD)(width * 3 * height), 0, 0, 0, 0};
	return (AM_MEDIA_TYPE){.majortype = MEDIATYPE_Video, .subtype = MEDIASUBTYPE_RGB24, .bFixedSizeSamples = TRUE, .lSampleSize = video->bmiHeader.biSizeImage,
		.formattype = FORMAT_VideoInfo, .cbFormat = sizeof *video, .pbFormat = (BYTE *)video};
}

/* The colour of a picture, blue first. */
static BYTE shade(int frame, int part) { return (BYTE)(part == 0 ? frame * 10 : part == 1 ? 128 : 40); }

/* Hands pictures of one colour to the first of the filters, which stand from the first to the file, and stops them. */
static int record(IBaseFilter **filters, int count, const AM_MEDIA_TYPE *type, int frames)
{
	ALLOCATOR_PROPERTIES wanted = {1, (LONG)type->lSampleSize, 1, 0}, actual;
	IMemAllocator *allocator = NULL;
	IMemInputPin *memory = NULL;
	IPin *const in = pin_of(filters[0], PINDIR_INPUT);
	int failed = 0;
	given_type = type;
	owner = filters[count - 1];
	if (!in || FAILED(IPin_ReceiveConnection(in, &source, type)) || FAILED(IPin_QueryInterface(in, &IID_IMemInputPin, (void **)&memory)))
		return 1;
	for (int index = 0; index + 1 < count; ++index)
		if (!join(filters[index], filters[index + 1]))
			return 2;
	if (FAILED(CoCreateInstance(&CLSID_MemoryAllocator, NULL, CLSCTX_INPROC_SERVER, &IID_IMemAllocator, (void **)&allocator)) ||
		FAILED(IMemAllocator_SetProperties(allocator, &wanted, &actual)) || FAILED(IMemAllocator_Commit(allocator)) ||
		FAILED(IMemInputPin_NotifyAllocator(memory, allocator, FALSE)))
		return 3;
	for (int index = count; index--;)
		if (FAILED(IBaseFilter_Run(filters[index], 0)))
			return 4;
	for (int frame = 0; frame < frames && !failed; ++frame) {
		REFERENCE_TIME start = (REFERENCE_TIME)frame * FRAME_TIME, stop = start + FRAME_TIME;
		IMediaSample *sample;
		BYTE *bytes;
		if (FAILED(IMemAllocator_GetBuffer(allocator, &sample, NULL, NULL, 0)))
			return 5;
		IMediaSample_GetPointer(sample, &bytes);
		for (int at = 0; at < WIDTH * HEIGHT * 3; ++at)
			bytes[at] = shade(frame, at % 3);
		IMediaSample_SetActualDataLength(sample, type->lSampleSize);
		IMediaSample_SetTime(sample, &start, &stop);
		IMediaSample_SetSyncPoint(sample, TRUE);
		if (IMemInputPin_Receive(memory, sample) != S_OK)
			failed = 6;
		IMediaSample_Release(sample);
	}
	if (FAILED(IPin_EndOfStream(in)))
		failed = failed ? failed : 7;
	for (int index = 0; index < count; ++index)
		IBaseFilter_Stop(filters[index]);
	IMemAllocator_Decommit(allocator);
	IMemAllocator_Release(allocator);
	IMemInputPin_Release(memory);
	IPin_Release(in);
	return failed;
}

/* The filter that writes the file, and the one before it; NULL for either when something is missing. */
static BOOL make_file(const WCHAR *path, BOOL old_index, IBaseFilter **mixer, IBaseFilter **writer)
{
	IFileSinkFilter *names;
	IConfigAviMux *settings;
	if (FAILED(CoCreateInstance(&CLSID_AviDest, NULL, CLSCTX_INPROC_SERVER, &IID_IBaseFilter, (void **)mixer)) ||
		FAILED(CoCreateInstance(&CLSID_FileWriter, NULL, CLSCTX_INPROC_SERVER, &IID_IBaseFilter, (void **)writer)) ||
		FAILED(IBaseFilter_QueryInterface(*writer, &IID_IFileSinkFilter, (void **)&names)) ||
		FAILED(IBaseFilter_QueryInterface(*mixer, &IID_IConfigAviMux, (void **)&settings)))
		return FALSE;
	DeleteFileW(path);
	const BOOL made = SUCCEEDED(IFileSinkFilter_SetFileName(names, path, NULL)) && SUCCEEDED(IConfigAviMux_SetOutputCompatibilityIndex(settings, old_index));
	IFileSinkFilter_Release(names);
	IConfigAviMux_Release(settings);
	return made;
}

/* ---- the codec among the installed ones ---- */

static BOOL value_is(IPropertyBag *bag, const WCHAR *name, const WCHAR *wanted)
{
	VARIANT value = {0};
	if (FAILED(IPropertyBag_Read(bag, name, &value, NULL)) || value.vt != VT_BSTR)
		return FALSE;
	const BOOL same = wanted ? !lstrcmpiW(value.bstrVal, wanted) : *value.bstrVal != 0;
	VariantClear(&value);
	return same;
}

static int find_codec(IBaseFilter **out)
{
	ICreateDevEnum *devices;
	IEnumMoniker *list = NULL;
	IMoniker *one;
	int failed = 20;
	if (FAILED(CoCreateInstance(&CLSID_SystemDeviceEnum, NULL, CLSCTX_INPROC_SERVER, &IID_ICreateDevEnum, (void **)&devices)) ||
		ICreateDevEnum_CreateClassEnumerator(devices, &CLSID_VideoCompressorCategory, &list, 0) != S_OK)
		return 21;
	while (IEnumMoniker_Next(list, 1, &one, NULL) == S_OK) {
		IPropertyBag *bag;
		WCHAR *name = NULL;
		IBindCtx *context;
		IMoniker *again = NULL;
		ULONG used;
		if (FAILED(IMoniker_BindToStorage(one, NULL, NULL, &IID_IPropertyBag, (void **)&bag)))
			return 22;
		/* A codec that only unpacks is not in the list. */
		if (value_is(bag, L"FccHandler", L"cvid"))
			return 23;
		if (value_is(bag, L"FccHandler", L"msvc")) {
			failed = !value_is(bag, L"FriendlyName", NULL) || !value_is(bag, L"CLSID", L"{D76E2820-1563-11CF-AC98-00AA004C0FA9}") ? 24 : 0;
			/* A program keeps the name of the codec it was told to use. */
			IMoniker_GetDisplayName(one, NULL, NULL, &name);
			CreateBindCtx(0, &context);
			if (!failed && (FAILED(MkParseDisplayName(context, name, &used, &again)) || FAILED(IMoniker_BindToObject(again, context, NULL, &IID_IBaseFilter, (void **)out))))
				failed = 25;
			if (again)
				IMoniker_Release(again);
			IBindCtx_Release(context);
			CoTaskMemFree(name);
		}
		IPropertyBag_Release(bag);
		IMoniker_Release(one);
	}
	IEnumMoniker_Release(list);
	ICreateDevEnum_Release(devices);
	return failed;
}

/* A whole picture every five, as the program asks. */
static int set_codec(IBaseFilter *codec)
{
	IAMVideoCompression *settings;
	IPin *const out = pin_of(codec, PINDIR_OUTPUT);
	LONG keys = 0, can = 0;
	double quality = 0;
	if (!out || FAILED(IPin_QueryInterface(out, &IID_IAMVideoCompression, (void **)&settings)))
		return 30;
	if (FAILED(IAMVideoCompression_GetInfo(settings, NULL, NULL, NULL, NULL, &keys, NULL, &quality, &can)) || keys != 15 || quality <= 0 || quality > 1 ||
		!(can & CompressionCaps_CanKeyFrame))
		return 31;
	if (FAILED(IAMVideoCompression_put_KeyFrameRate(settings, 5)) || FAILED(IAMVideoCompression_get_KeyFrameRate(settings, &keys)) || keys != 5 ||
		FAILED(IAMVideoCompression_put_Quality(settings, 1.0)))
		return 32;
	IAMVideoCompression_Release(settings);
	IPin_Release(out);
	return 0;
}

/* ---- what is in the file ---- */

static BOOL near_to(BYTE value, BYTE wanted) { return value + 16 >= wanted && value <= wanted + 16; }

static int check_film(const WCHAR *path)
{
	BITMAPINFOHEADER plain = {sizeof plain, WIDTH, HEIGHT, 1, 24, BI_RGB, WIDTH * HEIGHT * 3, 0, 0, 0, 0};
	AVISTREAMINFOW about;
	IAVIStream *film;
	IGetFrame *frames;
	int failed = 0;
	if (FAILED(AVIStreamOpenFromFileW(&film, path, streamtypeVIDEO, 0, OF_READ, NULL)))
		return 40;
	AVIStreamInfoW(film, &about, sizeof about);
	if (about.dwLength != FRAMES || about.fccHandler != mmioFOURCC('C', 'R', 'A', 'M'))
		failed = 41;
	else if (AVIStreamFindSample(film, 1, FIND_NEXT | FIND_KEY) != 5 || AVIStreamFindSample(film, 11, FIND_NEXT | FIND_KEY) != 15)
		failed = 42;
	else if (!(frames = AVIStreamGetFrameOpen(film, &plain)))
		failed = 43;
	else {
		for (int frame = 0; frame < FRAMES && !failed; frame += 7) {
			const BITMAPINFOHEADER *const picture = AVIStreamGetFrame(frames, frame);
			const BYTE *const at = picture ? (const BYTE *)picture + picture->biSize + (24 * WIDTH + 30) * 3 : NULL;
			if (!at || !near_to(at[0], shade(frame, 0)) || !near_to(at[1], shade(frame, 1)) || !near_to(at[2], shade(frame, 2)))
				failed = 44;
		}
		AVIStreamGetFrameClose(frames);
	}
	AVIStreamRelease(film);
	return failed;
}

/* Four words from a place in the file. */
static BOOL words_at(HANDLE file, ULONGLONG at, DWORD out[4])
{
	DWORD done;
	return SetFilePointerEx(file, (LARGE_INTEGER){.QuadPart = (LONGLONG)at}, NULL, FILE_BEGIN) && ReadFile(file, out, 16, &done, NULL) && done == 16;
}

/* What follows the first list of chunks: the older index when it was asked for, and the end of the file or another part. */
static int check_parts(const WCHAR *path, BOOL old_index, BOOL more)
{
	const HANDLE file = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
	DWORD head[4], size;
	ULONGLONG at = 12;
	int failed = 0;
	if (file == INVALID_HANDLE_VALUE || !words_at(file, 0, head) || head[0] != FOURCC_RIFF || head[2] != formtypeAVI)
		return 50;
	const ULONGLONG end = 8 + (ULONGLONG)head[1];
	BOOL indexed = FALSE;
	while (at + 16 <= end && words_at(file, at, head)) {
		indexed |= head[0] == ckidAVINEWINDEX;
		at += 8 + (ULONGLONG)head[1] + (head[1] & 1);
	}
	LARGE_INTEGER whole;
	GetFileSizeEx(file, &whole);
	if (at != end || indexed != old_index)
		failed = 51;
	else if (!more)
		failed = (ULONGLONG)whole.QuadPart == end ? 0 : 52;
	else if (end > 0x40000000 || !words_at(file, end, head) || head[0] != FOURCC_RIFF || head[2] != mmioFOURCC('A', 'V', 'I', 'X') || head[3] != FOURCC_LIST ||
		end + 8 + head[1] != (ULONGLONG)whole.QuadPart)
		failed = 53;
	/* The frames of the first part alone are in the main header. */
	else if (!words_at(file, 48, head) || (size = head[0]) >= 12 || size < 8)
		failed = 54;
	CloseHandle(file);
	return failed;
}

static void drop(IBaseFilter **filters, int count)
{
	for (int index = 0; index < count; ++index) {
		IPin *pin = pin_of(filters[index], PINDIR_INPUT);
		if (pin) {
			IPin_Disconnect(pin);
			IPin_Release(pin);
		}
		if ((pin = pin_of(filters[index], PINDIR_OUTPUT))) {
			IPin_Disconnect(pin);
			IPin_Release(pin);
		}
	}
	for (int index = 0; index < count; ++index)
		IBaseFilter_Release(filters[index]);
}

static int packed_film(BOOL old_index)
{
	VIDEOINFOHEADER video;
	const AM_MEDIA_TYPE type = picture_type(&video, WIDTH, HEIGHT);
	IBaseFilter *filters[3];
	int failed = find_codec(&filters[0]);
	if (failed || (failed = set_codec(filters[0])))
		return failed;
	if (!make_file(L"recorded.avi", old_index, &filters[1], &filters[2]))
		return 35;
	failed = record(filters, 3, &type, FRAMES);
	drop(filters, 3);
	if (!failed)
		failed = check_film(L"recorded.avi");
	if (!failed)
		failed = check_parts(L"recorded.avi", old_index, FALSE);
	DeleteFileW(L"recorded.avi");
	return failed;
}

/* Twelve pictures of a hundred megabytes, which one part of a file has no room for. */
static int long_film(void)
{
	VIDEOINFOHEADER video;
	const AM_MEDIA_TYPE type = picture_type(&video, 8192, 4096);
	AVISTREAMINFOW about = {0};
	IBaseFilter *filters[2];
	IAVIStream *film;
	LONG got = 0;
	if (!make_file(L"long.avi", TRUE, &filters[0], &filters[1]))
		return 60;
	int failed = record(filters, 2, &type, 12);
	drop(filters, 2);
	if (!failed)
		failed = check_parts(L"long.avi", TRUE, TRUE);
	if (!failed && FAILED(AVIStreamOpenFromFileW(&film, L"long.avi", streamtypeVIDEO, 0, OF_READ, NULL)))
		failed = 61;
	else if (!failed) {
		AVIStreamInfoW(film, &about, sizeof about);
		/* The last one is in the second part. */
		if (about.dwLength != 12 || AVIStreamSampleSize(film, 11, &got) || got != (LONG)type.lSampleSize)
			failed = 62;
		AVIStreamRelease(film);
	}
	DeleteFileW(L"long.avi");
	return failed;
}

int raven_entry(void)
{
	int failed;
	if (FAILED(CoInitialize(NULL)))
		return 100;
	AVIFileInit();
	if (!(failed = packed_film(TRUE)) && (failed = packed_film(FALSE)))
		failed += 100;
	if (!failed && (failed = long_film()))
		failed += 200;
	AVIFileExit();
	CoUninitialize();
	return failed;
}
