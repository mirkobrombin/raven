/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* The partner is an object of its own that holds the device. Its first method, which DirectComposition calls with the device locked before
 * it composes what the device drew, submits the work queued on the device's immediate context. DirectComposition also tells it, with the
 * device locked, when it made a texture it will draw into with Direct2D, before it draws into an area of one and after it drew: the work
 * queued on the device before the drawing is submitted, so that it lands first. Any other interface is the device's. */
#include "partner.h"

static const IID partner_iid = {0x26c5dc23, 0xe49c, 0x4b0a, {0x8f, 0x79, 0xe7, 0xb1, 0xac, 0x80, 0x4d, 0x32}};

typedef struct partner partner;
struct partner_table {
	HRESULT (STDMETHODCALLTYPE *QueryInterface)(partner *, REFIID, void **);
	ULONG (STDMETHODCALLTYPE *AddRef)(partner *);
	ULONG (STDMETHODCALLTYPE *Release)(partner *);
	HRESULT (STDMETHODCALLTYPE *submit)(partner *);
	/* Two methods DirectComposition has not been seen to call. */
	HRESULT (STDMETHODCALLTYPE *unseen[2])(partner *);
	/* The area comes by value. */
	void (STDMETHODCALLTYPE *before_drawing)(partner *, ID3D11Resource *, RECT);
	void (STDMETHODCALLTYPE *after_drawing)(partner *, ID3D11Resource *);
	void (STDMETHODCALLTYPE *made)(partner *, ID3D11Resource *);
};
struct partner {
	const struct partner_table *lpVtbl;
	LONG references;
	ID3D11Device *device;
};

BOOL is_partner(REFIID iid)
{
	const UINT64 *left = (const UINT64 *)iid, *right = (const UINT64 *)&partner_iid;
	return left[0] == right[0] && left[1] == right[1];
}

static HRESULT STDMETHODCALLTYPE partner_query(partner *self, REFIID iid, void **object)
{
	if (object && is_partner(iid)) {
		InterlockedIncrement(&self->references);
		*object = self;
		return S_OK;
	}
	return ID3D11Device_QueryInterface(self->device, iid, object);
}

static ULONG STDMETHODCALLTYPE partner_add(partner *self)
{
	return InterlockedIncrement(&self->references);
}

static ULONG STDMETHODCALLTYPE partner_release(partner *self)
{
	const LONG left = InterlockedDecrement(&self->references);
	if (!left) {
		ID3D11Device_Release(self->device);
		HeapFree(GetProcessHeap(), 0, self);
	}
	return left;
}

static HRESULT STDMETHODCALLTYPE partner_submit(partner *self)
{
	ID3D11DeviceContext *context = NULL;
	ID3D11Device_GetImmediateContext(self->device, &context);
	if (context) {
		ID3D11DeviceContext_Flush(context);
		ID3D11DeviceContext_Release(context);
	}
	return S_OK;
}

static HRESULT STDMETHODCALLTYPE partner_unseen(partner *self)
{
	return E_NOTIMPL;
}

static void STDMETHODCALLTYPE partner_before_drawing(partner *self, ID3D11Resource *resource, RECT area)
{
	partner_submit(self);
}

static void STDMETHODCALLTYPE partner_after_drawing(partner *self, ID3D11Resource *resource)
{
	partner_submit(self);
}

static void STDMETHODCALLTYPE partner_made(partner *self, ID3D11Resource *resource)
{
}

static const struct partner_table partner_table = {partner_query, partner_add, partner_release, partner_submit,
	{partner_unseen, partner_unseen}, partner_before_drawing, partner_after_drawing, partner_made};

HRESULT make_partner(ID3D11Device *device, void **object)
{
	partner *made = HeapAlloc(GetProcessHeap(), 0, sizeof(*made));
	if (!made) {
		ID3D11Device_Release(device);
		return E_OUTOFMEMORY;
	}
	made->lpVtbl = &partner_table;
	made->references = 1;
	made->device = device;
	*object = made;
	return S_OK;
}
