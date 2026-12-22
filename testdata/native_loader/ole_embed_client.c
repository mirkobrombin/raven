/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 *
 * Objects embedded in a document: the pictures kept of them, pictures without a program, links, the handler that stands for an object, and
 * how data travels in a call. The exit code names the first check that failed. */
#define COBJMACROS
#include <windows.h>
#include <ole2.h>

/* What the comparison of GUIDs in the headers becomes. */
int memcmp(const void *left, const void *right, size_t size)
{
	const unsigned char *a = left, *b = right;
	for (; size; --size, ++a, ++b)
		if (*a != *b)
			return *a - *b;
	return 0;
}

static const CLSID nobody = {0x7a1f0c55, 0x33d2, 0x4c0e, {0x9a, 0x11, 0x20, 0x4e, 0x5f, 0x66, 0x71, 0x82}};
static const CLSID picture_dib = {0x00000316, 0, 0, {0xc0, 0, 0, 0, 0, 0, 0, 0x46}};
static FORMATETC dib_format = {CF_DIB, NULL, DVASPECT_CONTENT, -1, TYMED_HGLOBAL};

static IStorage *new_storage(void)
{
	ILockBytes *bytes;
	IStorage *storage = NULL;
	if (!CreateILockBytesOnHGlobal(NULL, TRUE, &bytes))
		StgCreateDocfileOnILockBytes(bytes, STGM_CREATE | STGM_READWRITE | STGM_SHARE_EXCLUSIVE, 0, &storage);
	return storage;
}

/* Two by two red pixels, each a tenth of a millimetre. */
static STGMEDIUM red_square(void)
{
	STGMEDIUM medium = {TYMED_HGLOBAL};
	medium.hGlobal = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, sizeof(BITMAPINFOHEADER) + 16);
	BITMAPINFOHEADER *header = GlobalLock(medium.hGlobal);
	DWORD *pixels = (DWORD *)(header + 1);
	header->biSize = sizeof *header;
	header->biWidth = header->biHeight = 2;
	header->biPlanes = 1;
	header->biBitCount = 32;
	header->biXPelsPerMeter = header->biYPelsPerMeter = 10000;
	pixels[0] = pixels[1] = pixels[2] = pixels[3] = 0x00ff0000;
	GlobalUnlock(medium.hGlobal);
	return medium;
}

static COLORREF drawn_pixel(IUnknown *object)
{
	BITMAPINFO info = {{sizeof(BITMAPINFOHEADER), 8, 8, 1, 32, BI_RGB}};
	const RECT bounds = {0, 0, 8, 8};
	void *bits;
	HDC dc = CreateCompatibleDC(NULL);
	HBITMAP bitmap = CreateDIBSection(dc, &info, DIB_RGB_COLORS, &bits, NULL, 0);
	SelectObject(dc, bitmap);
	const HRESULT result = OleDraw(object, DVASPECT_CONTENT, dc, &bounds);
	const COLORREF colour = result ? CLR_INVALID : GetPixel(dc, 4, 4);
	DeleteDC(dc);
	DeleteObject(bitmap);
	return colour;
}

static int caching(IUnknown **filled)
{
	IUnknown *cache, *other;
	IOleCache *kept;
	IDataObject *data;
	IPersistStorage *persist;
	IViewObject2 *view;
	IStorage *storage = new_storage();
	STGMEDIUM medium = red_square(), copy;
	SIZEL size;
	DWORD connection;
	if (!storage || CreateDataCache(NULL, &nobody, &IID_IUnknown, (void **)&cache) || IUnknown_QueryInterface(cache, &IID_IOleCache, (void **)&kept) ||
		IUnknown_QueryInterface(cache, &IID_IDataObject, (void **)&data) || IUnknown_QueryInterface(cache, &IID_IPersistStorage, (void **)&persist))
		return 10;
	if (IOleCache_SetData(kept, &dib_format, &medium, FALSE) != OLE_E_BLANK || IOleCache_Cache(kept, &dib_format, 0, &connection) ||
		IOleCache_Cache(kept, &dib_format, 0, &connection) != CACHE_S_SAMECACHE || drawn_pixel(cache) != CLR_INVALID)
		return 11;
	if (IOleCache_SetData(kept, &dib_format, &medium, TRUE) || drawn_pixel(cache) != RGB(255, 0, 0) || IDataObject_GetData(data, &dib_format, &copy) ||
		copy.tymed != TYMED_HGLOBAL || copy.hGlobal == medium.hGlobal)
		return 12;
	ReleaseStgMedium(&copy);
	FORMATETC bitmap = {CF_BITMAP, NULL, DVASPECT_CONTENT, -1, TYMED_GDI};
	if (IDataObject_GetData(data, &bitmap, &copy) || copy.tymed != TYMED_GDI)
		return 13;
	ReleaseStgMedium(&copy);
	if (IPersistStorage_IsDirty(persist) != S_OK || IPersistStorage_Save(persist, storage, FALSE))
		return 14;
	if (CreateDataCache(NULL, &nobody, &IID_IUnknown, (void **)&other) || IUnknown_QueryInterface(other, &IID_IViewObject2, (void **)&view) ||
		IViewObject2_GetExtent(view, DVASPECT_CONTENT, -1, NULL, &size) != OLE_E_BLANK)
		return 15;
	IUnknown_QueryInterface(other, &IID_IPersistStorage, (void **)&persist);
	if (IPersistStorage_Load(persist, storage) || IViewObject2_GetExtent(view, DVASPECT_CONTENT, -1, NULL, &size) || size.cx != 20 || size.cy != 20 ||
		drawn_pixel(other) != RGB(255, 0, 0))
		return 16;
	*filled = cache;
	return 0;
}

static int pictures(IUnknown *filled)
{
	IDataObject *data;
	IOleObject *object;
	IPersistStorage *persist;
	IStorage *storage = new_storage();
	CLSID clsid;
	DWORD status = 0;
	LPOLESTR type;
	IUnknown_QueryInterface(filled, &IID_IDataObject, (void **)&data);
	if (OleQueryCreateFromData(data) != OLE_S_STATIC || OleQueryLinkFromData(data) != S_FALSE)
		return 20;
	if (OleCreateStaticFromData(data, &IID_IOleObject, OLERENDER_DRAW, NULL, NULL, storage, (void **)&object) || drawn_pixel((IUnknown *)object) != RGB(255, 0, 0))
		return 21;
	if (IOleObject_QueryInterface(object, &IID_IPersistStorage, (void **)&persist) || OleSave(persist, storage, TRUE) || ReadClassStg(storage, &clsid) ||
		!IsEqualCLSID(&clsid, &picture_dib))
		return 22;
	IPersistStorage_Release(persist);
	if (IOleObject_Release(object))
		return 23;
	if (OleLoad(storage, &IID_IOleObject, NULL, (void **)&object) || drawn_pixel((IUnknown *)object) != RGB(255, 0, 0) ||
		IOleObject_GetMiscStatus(object, DVASPECT_CONTENT, &status) || !(status & OLEMISC_STATIC))
		return 24;
	if (IOleObject_GetUserType(object, USERCLASSTYPE_FULL, &type) || lstrcmpW(type, L"Picture (Device Independent Bitmap)"))
		return 25;
	return IOleObject_DoVerb(object, OLEIVERB_SHOW, NULL, NULL, 0, NULL, NULL) == OLE_E_STATIC && !IOleObject_Release(object) ? 0 : 26;
}

static int links(void)
{
	IMoniker *source;
	IOleLink *link;
	IOleObject *object;
	IPersistStorage *persist;
	IStorage *storage = new_storage();
	LPOLESTR name;
	DWORD options, status;
	if (CreateFileMoniker(L"C:\\no such folder\\source.rvn", &source) || OleCreateLink(source, &IID_IOleLink, OLERENDER_NONE, NULL, NULL, storage, (void **)&link))
		return 30;
	if (IOleLink_SetUpdateOptions(link, OLEUPDATE_ONCALL) || IOleLink_QueryInterface(link, &IID_IPersistStorage, (void **)&persist) || OleSave(persist, storage, TRUE))
		return 31;
	IPersistStorage_Release(persist);
	if (IOleLink_Release(link) || OleLoad(storage, &IID_IOleLink, NULL, (void **)&link) || IOleLink_GetSourceDisplayName(link, &name) ||
		lstrcmpW(name, L"C:\\no such folder\\source.rvn") || IOleLink_GetUpdateOptions(link, &options) || options != OLEUPDATE_ONCALL)
		return 32;
	if (IOleLink_QueryInterface(link, &IID_IOleObject, (void **)&object) || OleIsRunning(object) || IOleObject_GetMiscStatus(object, DVASPECT_CONTENT, &status) ||
		!(status & OLEMISC_ISLINKOBJECT))
		return 33;
	return IOleLink_BindToSource(link, 0, NULL) == MK_E_CANTOPENFILE && IOleLink_BindIfRunning(link) == MK_E_UNAVAILABLE ? 0 : 34;
}

/* The program of the class: its object is a picture handler of its own. */
static ULONG WINAPI factory_reference(IClassFactory *self)
{
	(void)self;
	return 2;
}

static HRESULT WINAPI factory_query(IClassFactory *self, REFIID iid, void **out)
{
	(void)iid;
	*out = self;
	return S_OK;
}

static HRESULT WINAPI factory_create(IClassFactory *self, IUnknown *outer, REFIID iid, void **out)
{
	(void)self;
	return OleCreateDefaultHandler(&picture_dib, outer, iid, out);
}

static HRESULT WINAPI factory_lock(IClassFactory *self, BOOL lock)
{
	(void)self;
	(void)lock;
	return S_OK;
}

static IClassFactoryVtbl factory_table = {factory_query, factory_reference, factory_reference, factory_create, factory_lock};

static int handling(void)
{
	IClassFactory factory = {&factory_table};
	IOleObject *object;
	IDataObject *data;
	IUnknown *none;
	STGMEDIUM medium;
	if (OleCreate(&nobody, &IID_IUnknown, OLERENDER_NONE, NULL, NULL, new_storage(), (void **)&none) != REGDB_E_CLASSNOTREG || none)
		return 40;
	if (OleCreateDefaultHandler(&nobody, NULL, &IID_IOleObject, (void **)&object) || OleIsRunning(object) || OleRun((IUnknown *)object) == S_OK ||
		IOleObject_QueryInterface(object, &IID_IDataObject, (void **)&data) || IDataObject_GetData(data, &dib_format, &medium) != OLE_E_NOTRUNNING)
		return 41;
	IDataObject_Release(data);
	if (IOleObject_Release(object) || OleCreateEmbeddingHelper(&nobody, NULL, EMBDHLP_INPROC_SERVER, &factory, &IID_IOleObject, (void **)&object) || OleIsRunning(object))
		return 42;
	if (OleRun((IUnknown *)object) || !OleIsRunning(object) || IOleObject_Close(object, OLECLOSE_NOSAVE) || OleIsRunning(object))
		return 43;
	return IOleObject_Release(object) ? 44 : 0;
}

static int icons(void)
{
	HGLOBAL icon = OleMetafilePictFromIconAndLabel(LoadIconW(NULL, (LPCWSTR)IDI_APPLICATION), (LPOLESTR)L"A label", (LPOLESTR)L"C:\\source.exe", 2);
	const METAFILEPICT *picture = icon ? GlobalLock(icon) : NULL;
	if (!picture || picture->mm != MM_ANISOTROPIC || picture->xExt <= 0 || picture->yExt <= picture->xExt / 4 || !GetMetaFileBitsEx(picture->hMF, 0, NULL))
		return 50;
	HGLOBAL copy = OleDuplicateData(icon, CF_METAFILEPICT, 0);
	const METAFILEPICT *other = copy ? GlobalLock(copy) : NULL;
	if (!other || other->hMF == picture->hMF || GetMetaFileBitsEx(other->hMF, 0, NULL) != GetMetaFileBitsEx(picture->hMF, 0, NULL))
		return 51;
	return OleGetIconOfClass(&nobody, NULL, FALSE) ? 0 : 52;
}

static int travelling(void)
{
	static LPOLESTR names[] = {(LPOLESTR)L"one", (LPOLESTR)L"three", NULL};
	BYTE buffer[1024];
	ULONG elsewhere = MSHCTX_LOCAL, here = MSHCTX_INPROC;
	STGMEDIUM medium = red_square(), read;
	CLIPFORMAT format = (CLIPFORMAT)RegisterClipboardFormatW(L"Raven embedding test"), found = 0;
	SNB list = names, back = NULL;
	HGLOBAL memory;
	ULONG size = HGLOBAL_UserSize(&elsewhere, 0, &medium.hGlobal);
	if (size < 56 || HGLOBAL_UserMarshal(&elsewhere, buffer, &medium.hGlobal) > buffer + size || !HGLOBAL_UserUnmarshal(&elsewhere, buffer, &memory) ||
		memory == medium.hGlobal || GlobalSize(memory) != GlobalSize(medium.hGlobal))
		return 60;
	HGLOBAL_UserFree(&elsewhere, &memory);
	STGMEDIUM_UserMarshal(&here, buffer, &medium);
	STGMEDIUM_UserUnmarshal(&here, buffer, &read);
	if (read.tymed != TYMED_HGLOBAL || read.hGlobal != medium.hGlobal || read.pUnkForRelease)
		return 61;
	CLIPFORMAT_UserMarshal(&elsewhere, buffer, &format);
	CLIPFORMAT_UserUnmarshal(&elsewhere, buffer, &found);
	if (found != format)
		return 62;
	size = SNB_UserSize(&elsewhere, 0, &list);
	if (SNB_UserMarshal(&elsewhere, buffer, &list) != buffer + size || SNB_UserUnmarshal(&elsewhere, buffer, &back) != buffer + size || lstrcmpW(back[1], L"three") || back[2])
		return 63;
	SNB_UserFree(&elsewhere, &back);
	ReleaseStgMedium(&medium);
	return 0;
}

int raven_entry(void)
{
	IUnknown *filled = NULL;
	int failed;
	OleInitialize(NULL);
	failed = caching(&filled);
	if (!failed)
		failed = pictures(filled);
	if (!failed)
		failed = links();
	if (!failed)
		failed = handling();
	if (!failed)
		failed = icons();
	if (!failed)
		failed = travelling();
	OleUninitialize();
	return failed;
}
