/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 *
 * Objects embedded in a document: the pictures kept of them, pictures without a program, links, the handler that stands for an object, and
 * how data travels in a call. The exit code names the first check that failed. */
#define COBJMACROS
#include <windows.h>
#include <ole2.h>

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
