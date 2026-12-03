/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* DirectComposition's targets and visuals: the compositor's window targets and visuals, through the interfaces of the device. */

static const GUID IID_IDCompositionTarget = {0xeacdd04c, 0x117e, 0x4e17, {0x88, 0xf4, 0xd1, 0xb1, 0x2b, 0x0e, 0x3d, 0x89}};
static const GUID IID_IDCompositionVisual = {0x4d93059d, 0x097b, 0x4651, {0x9a, 0x60, 0xf0, 0xf2, 0x51, 0x16, 0xe2, 0xf3}};
static const GUID IID_IDCompositionVisual2 = {0xe8de1639, 0x4331, 0x4b26, {0xbc, 0x5f, 0x6a, 0x32, 0x1d, 0x34, 0x7a, 0x85}};

#define DCOMPOSITION_ERROR_WINDOW_ALREADY_COMPOSED ((HRESULT)0x88980800)

static void *IDCompositionTarget_table[4], *IDCompositionVisual_table[22];

static HRESULT STDMETHODCALLTYPE dcomp_device_CreateTargetForHwnd(void *iface, HWND window, BOOL topmost, void **out)
{
	struct target *target;
	HRESULT hr;
	if (!out)
		return E_INVALIDARG;
	*out = NULL;
	hr = make_target(dcomp_device_of(iface)->compositor, window, topmost, &target);
	if (hr == E_ACCESSDENIED)
		return DCOMPOSITION_ERROR_WINDOW_ALREADY_COMPOSED;
	if (FAILED(hr))
		return hr;
	node_add(&target->node, &IID_IDCompositionTarget, IDCompositionTarget_table);
	hr = hand_out(&target->node, &IID_IDCompositionTarget, out);
	node_release(&target->node);
	return hr;
}

static HRESULT STDMETHODCALLTYPE dcomp_device_CreateVisual(void *iface, void **out)
{
	struct visual *visual;
	HRESULT hr;
	if (!out)
		return E_INVALIDARG;
	*out = NULL;
	if (!(visual = make_visual(dcomp_device_of(iface)->compositor, TRUE)))
		return E_OUTOFMEMORY;
	node_add(&visual->node, &IID_IDCompositionVisual, IDCompositionVisual_table);
	node_add(&visual->node, &IID_IDCompositionVisual2, IDCompositionVisual_table);
	hr = hand_out(&visual->node, &IID_IDCompositionVisual2, out);
	node_release(&visual->node);
	return hr;
}

/* The face the compositor's own code takes a visual by. */
static void *winrt_face(struct visual *visual)
{
	return visual ? face_of(&visual->node, &IID___x_ABI_CWindows_CUI_CComposition_CIVisual) : NULL;
}

static struct visual *dcomp_visual(void *iface)
{
	return (struct visual *)node_from(iface, IDCompositionVisual_table);
}

static HRESULT STDMETHODCALLTYPE dcomp_target_SetRoot(void *iface, void *visual)
{
	struct visual *root = dcomp_visual(visual);
	if (visual && !root)
		return E_INVALIDARG;
	return target_put_Root(iface, winrt_face(root));
}

static HRESULT STDMETHODCALLTYPE dcomp_visual_SetOffsetX(void *iface, float value)
{
	EnterCriticalSection(&lock);
	visual_of(iface)->offset.X = value;
	LeaveCriticalSection(&lock);
	return S_OK;
}

static HRESULT STDMETHODCALLTYPE dcomp_visual_SetOffsetY(void *iface, float value)
{
	EnterCriticalSection(&lock);
	visual_of(iface)->offset.Y = value;
	LeaveCriticalSection(&lock);
	return S_OK;
}

/* A child goes above or below a sibling, or with none above or below every other. */
static HRESULT STDMETHODCALLTYPE dcomp_visual_AddVisual(void *iface, void *visual, BOOL above, void *reference)
{
	struct collection *children = visual_of(iface)->children;
	struct visual *child = dcomp_visual(visual), *sibling = dcomp_visual(reference);
	UINT at;
	if (!child || (reference && !sibling))
		return E_INVALIDARG;
	if (!sibling)
		at = above ? children->count : 0;
	else if ((at = collection_find(children, winrt_face(sibling))) == UINT_MAX)
		return E_INVALIDARG;
	else if (above)
		++at;
	return collection_insert(children, winrt_face(child), at);
}

static HRESULT STDMETHODCALLTYPE dcomp_visual_RemoveVisual(void *iface, void *visual)
{
	struct visual *child = dcomp_visual(visual);
	return child ? collection_Remove(&visual_of(iface)->children->node.faces[0], winrt_face(child)) : E_INVALIDARG;
}

static HRESULT STDMETHODCALLTYPE dcomp_visual_RemoveAllVisuals(void *iface)
{
	return collection_RemoveAll(&visual_of(iface)->children->node.faces[0]);
}

/* The modes have Windows.UI.Composition's values less one, whose first value is Inherit; backface visibility's Inherit is -1. */
#define DCOMP_MODE(name, field, last) \
	static HRESULT STDMETHODCALLTYPE dcomp_visual_##name(void *iface, int mode) \
	{ \
		if (mode < -1 || mode > (last)) \
			return E_INVALIDARG; \
		visual_of(iface)->field = mode + 1; \
		return S_OK; \
	}
DCOMP_MODE(SetBorderMode, border, 1)
DCOMP_MODE(SetCompositeMode, composite, 2)
DCOMP_MODE(SetBackFaceVisibility, backface, 1)

/* How bitmaps are sampled and how opacity applies to a subtree do not change what is drawn here. */
static HRESULT STDMETHODCALLTYPE dcomp_visual_SetBitmapInterpolationMode(void *iface, int mode)
{
	return mode < -1 || mode > 1 ? E_INVALIDARG : S_OK;
}

static HRESULT STDMETHODCALLTYPE dcomp_visual_SetOpacityMode(void *iface, int mode)
{
	return mode < -1 || mode > 1 ? E_INVALIDARG : S_OK;
}

STUB1(dcomp_visual, SetOffsetXAnimation)
STUB1(dcomp_visual, SetOffsetYAnimation)
STUB1(dcomp_visual, SetTransformObject)
STUB1(dcomp_visual, SetTransform)
STUB1(dcomp_visual, SetTransformParent)
STUB1(dcomp_visual, SetEffect)
STUB1(dcomp_visual, SetClipObject)
STUB1(dcomp_visual, SetClip)

/* A visual shows a surface DirectComposition draws into, or a swap chain, at its own size from the visual's offset. */
static HRESULT STDMETHODCALLTYPE dcomp_visual_SetContent(void *iface, IUnknown *content)
{
	struct visual *self = visual_of(iface);
	struct node *surface = content ? node_from(content, IDCompositionSurface_table) : NULL;
	struct brush *brush = NULL;
	void *made = NULL;
	if (surface)
		node_addref(surface);
	else if (content) {
		if (FAILED(interop_CreateCompositionSurfaceForSwapChain(&self->compositor->node.faces[0], content, &made)))
			return E_INVALIDARG;
		surface = node_of(made);
	}
	if (surface) {
		if (!(brush = make_brush(self->compositor, BRUSH_SURFACE))) {
			node_release(surface);
			return E_OUTOFMEMORY;
		}
		brush->surface = surface;
		brush->stretch = CompositionStretch_None;
		brush->horizontal = brush->vertical = 0;
	}
	EnterCriticalSection(&lock);
	node_release(self->brush ? &self->brush->node : NULL);
	self->brush = brush;
	self->content_sized = TRUE;
	LeaveCriticalSection(&lock);
	changed(self->compositor);
	return S_OK;
}

static void build_visual_tables(void)
{
	void *visual[] = {dcomp_visual_SetOffsetXAnimation, dcomp_visual_SetOffsetX, dcomp_visual_SetOffsetYAnimation, dcomp_visual_SetOffsetY,
		dcomp_visual_SetTransformObject, dcomp_visual_SetTransform, dcomp_visual_SetTransformParent, dcomp_visual_SetEffect,
		dcomp_visual_SetBitmapInterpolationMode, dcomp_visual_SetBorderMode, dcomp_visual_SetClipObject, dcomp_visual_SetClip,
		dcomp_visual_SetContent, dcomp_visual_AddVisual, dcomp_visual_RemoveVisual, dcomp_visual_RemoveAllVisuals,
		dcomp_visual_SetCompositeMode, dcomp_visual_SetOpacityMode, dcomp_visual_SetBackFaceVisibility};
	set_unknown(IDCompositionTarget_table);
	set_unknown(IDCompositionVisual_table);
	IDCompositionTarget_table[3] = dcomp_target_SetRoot;
	CopyMemory(IDCompositionVisual_table + 3, visual, sizeof(visual));
}
