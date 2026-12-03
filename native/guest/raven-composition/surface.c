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

static void build_surface_tables(void)
{
	set_unknown(IDCompositionSurface_table);
	set_unknown(IDCompositionSurfaceFactory_table);
}
