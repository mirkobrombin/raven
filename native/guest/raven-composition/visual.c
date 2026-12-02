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

STUB1(dcomp_visual, SetOffsetX)
STUB1(dcomp_visual, SetOffsetY)
STUB3(dcomp_visual, AddVisual)
STUB1(dcomp_visual, RemoveVisual)
STUB0(dcomp_visual, RemoveAllVisuals)
STUB1(dcomp_visual, SetBorderMode)
STUB1(dcomp_visual, SetCompositeMode)
STUB1(dcomp_visual, SetBackFaceVisibility)
STUB1(dcomp_visual, SetBitmapInterpolationMode)
STUB1(dcomp_visual, SetOpacityMode)
STUB1(dcomp_visual, SetOffsetXAnimation)
STUB1(dcomp_visual, SetOffsetYAnimation)
STUB1(dcomp_visual, SetTransformObject)
STUB1(dcomp_visual, SetTransform)
STUB1(dcomp_visual, SetTransformParent)
STUB1(dcomp_visual, SetEffect)
STUB1(dcomp_visual, SetClipObject)
STUB1(dcomp_visual, SetClip)
STUB1(dcomp_visual, SetContent)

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
