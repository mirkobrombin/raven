/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* DirectComposition's surfaces: textures a program draws into between BeginDraw and EndDraw, made by a surface factory over its
 * Direct3D device or by a device made with one, and shown as the content of a visual. A draw hands out the whole texture and the
 * offset of the part being drawn in it; what EndDraw ends is copied out as a swap chain's frame is when it is presented, and shows at
 * the device's next commit. */

static const GUID IID_IDCompositionSurface = {0xbb8a4953, 0x2c99, 0x4f5a, {0x96, 0xf5, 0x48, 0x19, 0x02, 0x7f, 0xa3, 0xac}};
static const GUID IID_IDCompositionVirtualSurface = {0xae471c51, 0x5f53, 0x4a24, {0x8d, 0x3e, 0xd0, 0xc3, 0x9c, 0x30, 0xb3, 0xf0}};
static const GUID IID_IDCompositionSurfaceFactory = {0xe334bc12, 0x3937, 0x4e02, {0x85, 0xeb, 0xfc, 0xf4, 0xeb, 0x30, 0xd2, 0xc8}};
static const GUID IID_ID2D1Device_dcomp = {0x47dd575d, 0xac05, 0x4cdd, {0x80, 0x49, 0x9b, 0x02, 0xcd, 0x16, 0xf4, 0x4c}};

#define DCOMPOSITION_ERROR_SURFACE_BEING_RENDERED ((HRESULT)0x88980801)
#define DCOMPOSITION_ERROR_SURFACE_NOT_BEING_RENDERED ((HRESULT)0x88980802)

static const WCHAR surface_factory_name[] = L"DirectComposition.SurfaceFactory";

static void *IDCompositionSurface_table[10], *IDCompositionSurfaceFactory_table[5];

struct surface_factory {
	struct node node;
	struct compositor *compositor;
	ID3D11Device *device;
};

static void surface_factory_destroy(struct node *base)
{
	struct surface_factory *self = (struct surface_factory *)base;
	ID3D11Device_Release(self->device);
	node_release(&self->compositor->node);
}

/* The Direct3D device a program draws with, given as itself or as its DXGI device. */
static HRESULT rendering_device(IUnknown *rendering, ID3D11Device **out)
{
	IUnknown *other = NULL;
	*out = NULL;
	if (!rendering)
		return E_INVALIDARG;
	if (SUCCEEDED(IUnknown_QueryInterface(rendering, &IID_ID3D11Device, (void **)out)))
		return S_OK;
	if (SUCCEEDED(IUnknown_QueryInterface(rendering, &IID_ID2D1Device_dcomp, (void **)&other))) {
		IUnknown_Release(other);
		return unimplemented("IDCompositionDevice", "surfaces drawn by a Direct2D device");
	}
	return E_INVALIDARG;
}

static HRESULT make_texture(ID3D11Device *device, UINT width, UINT height, DXGI_FORMAT format, ID3D11Texture2D **out)
{
	D3D11_TEXTURE2D_DESC desc = {width, height, 1, 1, format, {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE,
		0, 0};
	*out = NULL;
	return width && height ? ID3D11Device_CreateTexture2D(device, &desc, NULL, out) : S_OK;
}

/* A virtual surface may start empty and get its texture when it is resized. */
static HRESULT make_drawn_surface(struct compositor *compositor, ID3D11Device *device, UINT width, UINT height, DXGI_FORMAT format,
	DXGI_ALPHA_MODE alpha, BOOL virtual_surface, void **out)
{
	struct surface *surface;
	HRESULT hr;
	if (!out)
		return E_INVALIDARG;
	*out = NULL;
	if (format != DXGI_FORMAT_B8G8R8A8_UNORM && format != DXGI_FORMAT_R8G8B8A8_UNORM && format != DXGI_FORMAT_R16G16B16A16_FLOAT)
		return E_INVALIDARG;
	if (alpha != DXGI_ALPHA_MODE_PREMULTIPLIED && alpha != DXGI_ALPHA_MODE_IGNORE)
		return E_INVALIDARG;
	if ((!width || !height) && !virtual_surface)
		return E_INVALIDARG;
	if (!(surface = ALLOC(sizeof(*surface))))
		return E_OUTOFMEMORY;
	node_init(&surface->node, surface_name, surface_destroy);
	node_add(&surface->node, &IID_IDCompositionSurface, IDCompositionSurface_table);
	if (virtual_surface)
		node_add(&surface->node, &IID_IDCompositionVirtualSurface, IDCompositionSurface_table);
	node_add(&surface->node, &IID___x_ABI_CWindows_CUI_CComposition_CICompositionSurface, ICompositionSurface_table);
	surface->compositor = compositor;
	node_addref(&compositor->node);
	surface->device = device;
	ID3D11Device_AddRef(device);
	surface->format = format;
	if (FAILED(hr = make_texture(device, width, height, format, &surface->texture))) {
		node_release(&surface->node);
		return hr;
	}
	surface->width = surface->texture ? width : 0;
	surface->height = surface->texture ? height : 0;
	EnterCriticalSection(&lock);
	surface->next_watched = watched;
	watched = surface;
	LeaveCriticalSection(&lock);
	hr = hand_out(&surface->node, virtual_surface ? &IID_IDCompositionVirtualSurface : &IID_IDCompositionSurface, out);
	node_release(&surface->node);
	return hr;
}

static struct surface *drawn_surface(void *iface)
{
	return (struct surface *)node_of(iface);
}

/* What a draw changed shows at the next commit, as the program's device has drawn it by then: a compositor that batches its drawing
 * runs it after EndDraw. */
static void await_part(struct surface *self, const RECT *part)
{
	EnterCriticalSection(&lock);
	if (self->awaiting)
		UnionRect(&self->awaited, &self->awaited, part);
	else
		self->awaited = *part;
	self->awaiting = TRUE;
	LeaveCriticalSection(&lock);
	changed(self->compositor);
}

/* A commit copies out what the compositor's surfaces were drawn since the last, a few at a time outside the lock. */
static void capture_awaited(struct compositor *compositor)
{
	struct surface *taken[16], *surface;
	RECT parts[16];
	UINT count, index;
	do {
		count = 0;
		EnterCriticalSection(&lock);
		for (surface = watched; surface && count < ARRAYSIZE(taken); surface = surface->next_watched)
			if (surface->compositor == compositor && surface->awaiting) {
				surface->awaiting = FALSE;
				node_addref(&surface->node);
				parts[count] = surface->awaited;
				taken[count++] = surface;
			}
		LeaveCriticalSection(&lock);
		for (index = 0; index < count; ++index) {
			capture_frame(taken[index], 0, &parts[index]);
			mark_presented(taken[index]);
			node_release(&taken[index]->node);
		}
	} while (count == ARRAYSIZE(taken));
}

static HRESULT STDMETHODCALLTYPE dcomp_surface_BeginDraw(void *iface, const RECT *update, REFIID iid, void **out, POINT *offset)
{
	struct surface *self = drawn_surface(iface);
	RECT part, whole;
	HRESULT hr;
	if (!out || !offset)
		return E_INVALIDARG;
	*out = NULL;
	EnterCriticalSection(&lock);
	SetRect(&whole, 0, 0, (int)self->width, (int)self->height);
	part = update ? *update : whole;
	if (self->being_drawn)
		hr = DCOMPOSITION_ERROR_SURFACE_BEING_RENDERED;
	else if (!self->texture || IsRectEmpty(&part) || part.left < 0 || part.top < 0 || part.right > whole.right || part.bottom > whole.bottom)
		hr = E_INVALIDARG;
	else if (SUCCEEDED(hr = ID3D11Texture2D_QueryInterface(self->texture, iid, out))) {
		self->being_drawn = TRUE;
		self->update = part;
		offset->x = part.left;
		offset->y = part.top;
	}
	LeaveCriticalSection(&lock);
	if (hr == E_NOINTERFACE)
		return unimplemented("IDCompositionSurface", "BeginDraw for an interface other than the texture's");
	return hr;
}

static HRESULT STDMETHODCALLTYPE dcomp_surface_EndDraw(void *iface)
{
	struct surface *self = drawn_surface(iface);
	RECT part;
	EnterCriticalSection(&lock);
	if (!self->being_drawn) {
		LeaveCriticalSection(&lock);
		return DCOMPOSITION_ERROR_SURFACE_NOT_BEING_RENDERED;
	}
	self->being_drawn = FALSE;
	part = self->update;
	LeaveCriticalSection(&lock);
	await_part(self, &part);
	return S_OK;
}

/* Suspending a draw lets a program use its device for something else meanwhile; the texture is the program's either way. */
static HRESULT STDMETHODCALLTYPE dcomp_surface_SuspendDraw(void *iface)
{
	return drawn_surface(iface)->being_drawn ? S_OK : DCOMPOSITION_ERROR_SURFACE_NOT_BEING_RENDERED;
}

static HRESULT STDMETHODCALLTYPE dcomp_surface_ResumeDraw(void *iface)
{
	return drawn_surface(iface)->being_drawn ? S_OK : DCOMPOSITION_ERROR_SURFACE_NOT_BEING_RENDERED;
}

/* Moves the part `scroll` names by an offset, keeping what lands inside `clip`; both default to the whole surface. */
static HRESULT STDMETHODCALLTYPE dcomp_surface_Scroll(void *iface, const RECT *scroll, const RECT *clip, int dx, int dy)
{
	struct surface *self = drawn_surface(iface);
	ID3D11Texture2D *texture = NULL, *copy = NULL;
	ID3D11Device *device = NULL;
	ID3D11DeviceContext *context = NULL;
	ID3D10Multithread *guard;
	D3D11_TEXTURE2D_DESC desc;
	RECT whole, source, destination, kept;
	HRESULT hr;
	if (self->being_drawn)
		return DCOMPOSITION_ERROR_SURFACE_BEING_RENDERED;
	if (FAILED(hr = surface_buffer(self, 0, &texture)))
		return hr;
	SetRect(&whole, 0, 0, (int)self->width, (int)self->height);
	if (!IntersectRect(&source, scroll ? scroll : &whole, &whole) || !IntersectRect(&kept, clip ? clip : &whole, &whole)) {
		ID3D11Texture2D_Release(texture);
		return S_OK;
	}
	destination = source;
	OffsetRect(&destination, dx, dy);
	if (!IntersectRect(&destination, &destination, &kept)) {
		ID3D11Texture2D_Release(texture);
		return S_OK;
	}
	source = destination;
	OffsetRect(&source, -dx, -dy);
	ID3D11Texture2D_GetDesc(texture, &desc);
	ID3D11Texture2D_GetDevice(texture, &device);
	ID3D11Device_GetImmediateContext(device, &context);
	guard = hold_device(device);
	/* Source and destination may overlap: the part goes through a copy of its own. */
	desc.Width = (UINT)(source.right - source.left);
	desc.Height = (UINT)(source.bottom - source.top);
	desc.BindFlags = 0;
	if (SUCCEEDED(hr = ID3D11Device_CreateTexture2D(device, &desc, NULL, &copy))) {
		const D3D11_BOX from = {(UINT)source.left, (UINT)source.top, 0, (UINT)source.right, (UINT)source.bottom, 1};
		ID3D11DeviceContext_CopySubresourceRegion(context, (ID3D11Resource *)copy, 0, 0, 0, 0, (ID3D11Resource *)texture, 0, &from);
		ID3D11DeviceContext_CopySubresourceRegion(context, (ID3D11Resource *)texture, 0, (UINT)destination.left, (UINT)destination.top, 0,
			(ID3D11Resource *)copy, 0, NULL);
		ID3D11Texture2D_Release(copy);
	}
	release_device(guard);
	ID3D11DeviceContext_Release(context);
	ID3D11Device_Release(device);
	ID3D11Texture2D_Release(texture);
	if (SUCCEEDED(hr))
		await_part(self, &destination);
	return hr;
}

/* A virtual surface keeps what it had where its old and new sizes overlap. */
static HRESULT STDMETHODCALLTYPE dcomp_surface_Resize(void *iface, UINT width, UINT height)
{
	struct surface *self = drawn_surface(iface);
	ID3D11Texture2D *old = NULL, *made = NULL;
	ID3D11Device *device = self->device;
	ID3D11DeviceContext *context = NULL;
	ID3D10Multithread *guard;
	HRESULT hr;
	if (self->being_drawn)
		return DCOMPOSITION_ERROR_SURFACE_BEING_RENDERED;
	surface_buffer(self, 0, &old);
	if (SUCCEEDED(hr = make_texture(device, width, height, self->format, &made)) && made && old) {
		const D3D11_BOX overlap = {0, 0, 0, min(width, self->width), min(height, self->height), 1};
		ID3D11Device_GetImmediateContext(device, &context);
		guard = hold_device(device);
		ID3D11DeviceContext_CopySubresourceRegion(context, (ID3D11Resource *)made, 0, 0, 0, 0, (ID3D11Resource *)old, 0, &overlap);
		release_device(guard);
		ID3D11DeviceContext_Release(context);
	}
	if (SUCCEEDED(hr)) {
		EnterCriticalSection(&lock);
		if (self->texture)
			ID3D11Texture2D_Release(self->texture);
		self->texture = made;
		self->width = made ? width : 0;
		self->height = made ? height : 0;
		LeaveCriticalSection(&lock);
		if (made) {
			const RECT whole = {0, 0, (LONG)width, (LONG)height};
			await_part(self, &whole);
		} else
			changed(self->compositor);
	}
	if (old)
		ID3D11Texture2D_Release(old);
	return hr;
}

/* Trimming says which parts a program still needs; the texture keeps them all. */
static HRESULT STDMETHODCALLTYPE dcomp_surface_Trim(void *iface, const RECT *rectangles, UINT count)
{
	return count && !rectangles ? E_INVALIDARG : S_OK;
}

static struct surface_factory *surface_factory_of(void *iface)
{
	return (struct surface_factory *)node_of(iface);
}

static HRESULT STDMETHODCALLTYPE surface_factory_CreateSurface(void *iface, UINT width, UINT height, DXGI_FORMAT format, DXGI_ALPHA_MODE alpha,
	void **out)
{
	struct surface_factory *self = surface_factory_of(iface);
	return make_drawn_surface(self->compositor, self->device, width, height, format, alpha, FALSE, out);
}

static HRESULT STDMETHODCALLTYPE surface_factory_CreateVirtualSurface(void *iface, UINT width, UINT height, DXGI_FORMAT format,
	DXGI_ALPHA_MODE alpha, void **out)
{
	struct surface_factory *self = surface_factory_of(iface);
	return make_drawn_surface(self->compositor, self->device, width, height, format, alpha, TRUE, out);
}

static HRESULT STDMETHODCALLTYPE dcomp_device_CreateSurfaceFactory(void *iface, IUnknown *rendering, void **out)
{
	struct compositor *compositor = dcomp_device_of(iface)->compositor;
	struct surface_factory *factory;
	ID3D11Device *device;
	HRESULT hr;
	if (!out)
		return E_INVALIDARG;
	*out = NULL;
	if (FAILED(hr = rendering_device(rendering, &device)))
		return hr;
	if (!(factory = ALLOC(sizeof(*factory)))) {
		ID3D11Device_Release(device);
		return E_OUTOFMEMORY;
	}
	node_init(&factory->node, surface_factory_name, surface_factory_destroy);
	node_add(&factory->node, &IID_IDCompositionSurfaceFactory, IDCompositionSurfaceFactory_table);
	factory->compositor = compositor;
	node_addref(&compositor->node);
	factory->device = device;
	hr = hand_out(&factory->node, &IID_IDCompositionSurfaceFactory, out);
	node_release(&factory->node);
	return hr;
}

/* A device made with a rendering device makes surfaces over it, as a factory over it does. */
static HRESULT device_surface(void *iface, UINT width, UINT height, DXGI_FORMAT format, DXGI_ALPHA_MODE alpha, BOOL virtual_surface,
	void **out)
{
	struct dcomp_device *self = dcomp_device_of(iface);
	ID3D11Device *device;
	HRESULT hr;
	if (out)
		*out = NULL;
	if (FAILED(hr = rendering_device(self->rendering, &device)))
		return hr;
	hr = make_drawn_surface(self->compositor, device, width, height, format, alpha, virtual_surface, out);
	ID3D11Device_Release(device);
	return hr;
}

static HRESULT STDMETHODCALLTYPE dcomp_device_CreateSurface(void *iface, UINT width, UINT height, DXGI_FORMAT format, DXGI_ALPHA_MODE alpha,
	void **out)
{
	return device_surface(iface, width, height, format, alpha, FALSE, out);
}

static HRESULT STDMETHODCALLTYPE dcomp_device_CreateVirtualSurface(void *iface, UINT width, UINT height, DXGI_FORMAT format,
	DXGI_ALPHA_MODE alpha, void **out)
{
	return device_surface(iface, width, height, format, alpha, TRUE, out);
}

static void build_surface_tables(void)
{
	void *surface[] = {dcomp_surface_BeginDraw, dcomp_surface_EndDraw, dcomp_surface_SuspendDraw, dcomp_surface_ResumeDraw, dcomp_surface_Scroll,
		dcomp_surface_Resize, dcomp_surface_Trim};
	set_unknown(IDCompositionSurface_table);
	set_unknown(IDCompositionSurfaceFactory_table);
	CopyMemory(IDCompositionSurface_table + 3, surface, sizeof(surface));
	IDCompositionSurfaceFactory_table[3] = surface_factory_CreateSurface;
	IDCompositionSurfaceFactory_table[4] = surface_factory_CreateVirtualSurface;
}
