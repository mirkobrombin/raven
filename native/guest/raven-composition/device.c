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
#define STUB5(face, method) \
	static HRESULT STDMETHODCALLTYPE face##_##method(void *self, DWORD a, DWORD b, DWORD c, DWORD d, DWORD e) \
	{ \
		return unimplemented(#face, #method); \
	}

struct dcomp_device {
	struct node node;
	struct compositor *compositor;
	IUnknown *rendering; /* the device that draws the surfaces, when the program gave one */
};

static void *IDCompositionDevice_table[28], *IDCompositionDesktopDevice_table[27];

static struct dcomp_device *dcomp_device_of(void *iface)
{
	return (struct dcomp_device *)node_of(iface);
}

static void dcomp_device_destroy(struct node *base)
{
	struct dcomp_device *self = (struct dcomp_device *)base;
	if (self->rendering)
		IUnknown_Release(self->rendering);
	node_release(&self->compositor->node);
}

static HRESULT STDMETHODCALLTYPE dcomp_device_Commit(void *iface)
{
	commit(dcomp_device_of(iface)->compositor);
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

