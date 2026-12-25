/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* DirectComposition's device, which desktop programs and the Windows App SDK's own compositor use to build a tree of visuals for a
 * window. It is another face of the layer above: a device keeps a compositor, and shows the changes to its tree only when the
 * program commits them, where a compositor commits them by itself.
 *
 * The tables follow the order of the methods in the interfaces Windows defines, where a method that takes an animation comes before
 * the one of the same name that takes a value. Every parameter is four bytes wide in a 32-bit program. */

static const GUID IID_IDCompositionDevice = {0xc37ea93a, 0xe7aa, 0x450d, {0xb1, 0x6f, 0x97, 0x46, 0xcb, 0x04, 0x07, 0xf3}};
static const GUID IID_IDCompositionDevice2 = {0x75f6468d, 0x1b8e, 0x447c, {0x9b, 0xc6, 0x75, 0xfe, 0xa8, 0x0b, 0x5b, 0x25}};
static const GUID IID_IDCompositionDesktopDevice = {0x5f4633fe, 0x1e08, 0x4cb8, {0x8c, 0x75, 0xce, 0x24, 0x33, 0x3f, 0x56, 0x02}};

static const WCHAR dcomp_device_name[] = L"DirectComposition.Device";

/* Methods nobody wrote yet, by how many parameters they take. */
#define STUB0(face, method) \
	static HRESULT STDMETHODCALLTYPE face##_##method(void *self) { return unimplemented(#face, #method); }
#define STUB1(face, method) \
	static HRESULT STDMETHODCALLTYPE face##_##method(void *self, DWORD a) { return unimplemented(#face, #method); }
#define STUB2(face, method) \
	static HRESULT STDMETHODCALLTYPE face##_##method(void *self, DWORD a, DWORD b) { return unimplemented(#face, #method); }
#define STUB3(face, method) \
	static HRESULT STDMETHODCALLTYPE face##_##method(void *self, DWORD a, DWORD b, DWORD c) { return unimplemented(#face, #method); }

struct dcomp_device {
	struct node node;
	struct compositor *compositor;
	IUnknown *rendering; /* the device that draws the surfaces, when the program gave one */
	UINT batch; /* the batch of changes being built; the one before is the last done */
	HANDLE completion; /* set whenever a commit is done */
	IUnknown *partner; /* an interop compositor's: what its maker gave to be told of changes */
};

static void committed_batch(struct dcomp_device *self);
static void forget_device(struct dcomp_device *self);
static void add_private_faces(struct dcomp_device *self);

static void *IDCompositionDevice_table[28], *IDCompositionDesktopDevice_table[27];

static struct dcomp_device *dcomp_device_of(void *iface)
{
	return (struct dcomp_device *)node_of(iface);
}

static void dcomp_device_destroy(struct node *base)
{
	struct dcomp_device *self = (struct dcomp_device *)base;
	forget_device(self);
	if (self->rendering)
		IUnknown_Release(self->rendering);
	if (self->partner)
		IUnknown_Release(self->partner);
	self->compositor->outer = NULL;
	node_release(&self->compositor->node);
}

static HRESULT STDMETHODCALLTYPE dcomp_device_Commit(void *iface)
{
	commit(dcomp_device_of(iface)->compositor);
	committed_batch(dcomp_device_of(iface));
	return S_OK;
}

/* A commit is drawn before it returns. */
static HRESULT STDMETHODCALLTYPE dcomp_device_WaitForCommitCompletion(void *iface)
{
	return S_OK;
}

typedef struct {
	LARGE_INTEGER lastFrameTime;
	DXGI_RATIONAL currentCompositionRate;
	LARGE_INTEGER currentTime, timeFrequency, nextEstimatedFrameTime;
} frame_statistics;

/* The compositor's frames come sixty times a second, as its clock ticks (see DCompositionWaitForCompositorClock). */
static HRESULT STDMETHODCALLTYPE dcomp_device_GetFrameStatistics(void *iface, frame_statistics *statistics)
{
	LARGE_INTEGER now, frequency;
	if (!statistics)
		return E_INVALIDARG;
	QueryPerformanceCounter(&now);
	QueryPerformanceFrequency(&frequency);
	statistics->currentTime = now;
	statistics->timeFrequency = frequency;
	statistics->currentCompositionRate.Numerator = 60;
	statistics->currentCompositionRate.Denominator = 1;
	statistics->lastFrameTime.QuadPart = now.QuadPart - now.QuadPart % (frequency.QuadPart / 60);
	statistics->nextEstimatedFrameTime.QuadPart = statistics->lastFrameTime.QuadPart + frequency.QuadPart / 60;
	return S_OK;
}

static HRESULT STDMETHODCALLTYPE dcomp_device_CheckDeviceState(void *iface, BOOL *valid)
{
	if (!valid)
		return E_INVALIDARG;
	*valid = TRUE;
	return S_OK;
}

STUB2(dcomp_device, CreateSurfaceFromHandle)
STUB2(dcomp_device, CreateSurfaceFromHwnd)
STUB1(dcomp_device, CreateTranslateTransform)
STUB1(dcomp_device, CreateScaleTransform)
STUB1(dcomp_device, CreateRotateTransform)
STUB1(dcomp_device, CreateSkewTransform)
STUB1(dcomp_device, CreateMatrixTransform)
STUB3(dcomp_device, CreateTransformGroup)
STUB1(dcomp_device, CreateTranslateTransform3D)
STUB1(dcomp_device, CreateScaleTransform3D)
STUB1(dcomp_device, CreateRotateTransform3D)
STUB1(dcomp_device, CreateMatrixTransform3D)
STUB3(dcomp_device, CreateTransform3DGroup)
STUB1(dcomp_device, CreateEffectGroup)
STUB1(dcomp_device, CreateRectangleClip)
STUB1(dcomp_device, CreateAnimation)

static HRESULT STDMETHODCALLTYPE dcomp_device_CreateTargetForHwnd(void *iface, HWND window, BOOL topmost, void **out);
static HRESULT STDMETHODCALLTYPE dcomp_device_CreateVisual(void *iface, void **out);
static HRESULT STDMETHODCALLTYPE dcomp_device_CreateSurfaceFactory(void *iface, IUnknown *rendering, void **out);
static HRESULT STDMETHODCALLTYPE dcomp_device_CreateSurface(void *iface, UINT width, UINT height, DXGI_FORMAT format, DXGI_ALPHA_MODE alpha,
	void **out);
static HRESULT STDMETHODCALLTYPE dcomp_device_CreateVirtualSurface(void *iface, UINT width, UINT height, DXGI_FORMAT format,
	DXGI_ALPHA_MODE alpha, void **out);

/* The methods both devices share, from Commit on, then those of the desktop device. */
static void build_device_tables(void)
{
	void *shared[] = {dcomp_device_Commit, dcomp_device_WaitForCommitCompletion, dcomp_device_GetFrameStatistics};
	void *device[] = {dcomp_device_CreateTargetForHwnd, dcomp_device_CreateVisual, dcomp_device_CreateSurface,
		dcomp_device_CreateVirtualSurface, dcomp_device_CreateSurfaceFromHandle, dcomp_device_CreateSurfaceFromHwnd};
	void *device2[] = {dcomp_device_CreateVisual, dcomp_device_CreateSurfaceFactory, dcomp_device_CreateSurface,
		dcomp_device_CreateVirtualSurface};
	void *transforms[] = {dcomp_device_CreateTranslateTransform, dcomp_device_CreateScaleTransform, dcomp_device_CreateRotateTransform,
		dcomp_device_CreateSkewTransform, dcomp_device_CreateMatrixTransform, dcomp_device_CreateTransformGroup,
		dcomp_device_CreateTranslateTransform3D, dcomp_device_CreateScaleTransform3D, dcomp_device_CreateRotateTransform3D,
		dcomp_device_CreateMatrixTransform3D, dcomp_device_CreateTransform3DGroup, dcomp_device_CreateEffectGroup,
		dcomp_device_CreateRectangleClip, dcomp_device_CreateAnimation};
	void *desktop[] = {dcomp_device_CreateTargetForHwnd, dcomp_device_CreateSurfaceFromHandle, dcomp_device_CreateSurfaceFromHwnd};
	set_unknown(IDCompositionDevice_table);
	set_unknown(IDCompositionDesktopDevice_table);
	CopyMemory(IDCompositionDevice_table + 3, shared, sizeof(shared));
	CopyMemory(IDCompositionDevice_table + 6, device, sizeof(device));
	CopyMemory(IDCompositionDevice_table + 12, transforms, sizeof(transforms));
	IDCompositionDevice_table[26] = dcomp_device_CreateAnimation;
	IDCompositionDevice_table[27] = dcomp_device_CheckDeviceState;
	CopyMemory(IDCompositionDesktopDevice_table + 3, shared, sizeof(shared));
	CopyMemory(IDCompositionDesktopDevice_table + 6, device2, sizeof(device2));
	CopyMemory(IDCompositionDesktopDevice_table + 10, transforms, sizeof(transforms));
	CopyMemory(IDCompositionDesktopDevice_table + 24, desktop, sizeof(desktop));
}

/* DCompositionCreateDevice, 2 and 3: a device on its own compositor, drawing surfaces with the device given, when there is one. An interop
 * compositor is such a device that is also its compositor, answering the compositor's interfaces as well. */
static HRESULT create_device(IUnknown *rendering, BOOL interop, IUnknown *partner, REFIID iid, void **out)
{
	struct dcomp_device *self;
	HRESULT hr;
	if (!out)
		return E_INVALIDARG;
	*out = NULL;
	if (!(self = ALLOC(sizeof(*self))))
		return E_OUTOFMEMORY;
	if (!(self->compositor = make_compositor())) {
		FREE(self);
		return E_OUTOFMEMORY;
	}
	self->compositor->manual = TRUE;
	node_init(&self->node, dcomp_device_name, dcomp_device_destroy);
	node_add(&self->node, &IID_IDCompositionDesktopDevice, IDCompositionDesktopDevice_table);
	node_add(&self->node, &IID_IDCompositionDevice2, IDCompositionDesktopDevice_table);
	node_add(&self->node, &IID_IDCompositionDevice, IDCompositionDevice_table);
	add_private_faces(self);
	if (interop) {
		if ((self->partner = partner))
			IUnknown_AddRef(partner);
		self->compositor->outer = &self->node;
		node_add(&self->node, &IID___x_ABI_CWindows_CUI_CComposition_CICompositionObject, ICompositionObject_table);
		node_add(&self->node, &IID___x_ABI_CWindows_CUI_CComposition_CICompositor, ICompositor_table);
		node_add(&self->node, &IID___x_ABI_CWindows_CUI_CComposition_CICompositorInterop, ICompositorInterop_table);
		node_add(&self->node, &IID___x_ABI_CWindows_CFoundation_CIClosable, IClosable_table);
		add_compositor_versions(&self->node);
	}
	self->batch = 1;
	if ((self->rendering = rendering))
		IUnknown_AddRef(rendering);
	hr = hand_out(&self->node, iid, out);
	node_release(&self->node);
	return hr;
}

/* The surfaces here are not shared through handles, neither with other processes nor with a swap chain, and programs then present to a
 * window or to a visual. */
__declspec(dllexport) HRESULT WINAPI DCompositionCreateSurfaceHandle(DWORD access, SECURITY_ATTRIBUTES *security, HANDLE *handle)
{
	if (!handle)
		return E_INVALIDARG;
	*handle = NULL;
	return DXGI_ERROR_UNSUPPORTED;
}

__declspec(dllexport) HRESULT WINAPI DCompositionCreateDevice(IUnknown *dxgi, REFIID iid, void **out)
{
	return create_device(dxgi, FALSE, NULL, iid, out);
}

__declspec(dllexport) HRESULT WINAPI DCompositionCreateDevice2(IUnknown *rendering, REFIID iid, void **out)
{
	return create_device(rendering, FALSE, NULL, iid, out);
}

__declspec(dllexport) HRESULT WINAPI DCompositionCreateDevice3(IUnknown *rendering, REFIID iid, void **out)
{
	return create_device(rendering, FALSE, NULL, iid, out);
}
