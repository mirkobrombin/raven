/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Trees of frames, which the program makes and the library walks. */
#include "mesh.h"

HRESULT WINAPI D3DXFrameDestroy(D3DXFRAME *frame, ID3DXAllocateHierarchy *maker)
{
	if (!frame || !maker)
		return D3DERR_INVALIDCALL;
	while (frame) {
		D3DXFRAME *const next = frame->pFrameSibling;
		D3DXMESHCONTAINER *container = frame->pMeshContainer;
		HRESULT result = frame->pFrameFirstChild ? D3DXFrameDestroy(frame->pFrameFirstChild, maker) : D3D_OK;
		while (SUCCEEDED(result) && container) {
			D3DXMESHCONTAINER *const after = container->pNextMeshContainer;
			result = maker->lpVtbl->DestroyMeshContainer(maker, container);
			container = after;
		}
		if (FAILED(result) || FAILED(result = maker->lpVtbl->DestroyFrame(maker, frame)))
			return result;
		frame = next;
	}
	return D3D_OK;
}

HRESULT WINAPI D3DXFrameAppendChild(D3DXFRAME *parent, const D3DXFRAME *child)
{
	if (!parent || !child)
		return D3DERR_INVALIDCALL;
	D3DXFRAME **last = &parent->pFrameFirstChild;
	while (*last)
		last = &(*last)->pFrameSibling;
	*last = (D3DXFRAME *)child;
	return D3D_OK;
}

/* Those beside a frame come before those below it. Without a name it looks for a frame that has none. */
D3DXFRAME *WINAPI D3DXFrameFind(const D3DXFRAME *root, const char *name)
{
	for (const D3DXFRAME *frame = root; frame; frame = frame->pFrameSibling)
		if (name ? frame->Name && !strcmp(frame->Name, name) : !frame->Name)
			return (D3DXFRAME *)frame;
	for (const D3DXFRAME *frame = root; frame; frame = frame->pFrameSibling) {
		D3DXFRAME *const found = D3DXFrameFind(frame->pFrameFirstChild, name);
		if (found)
			return found;
	}
	return NULL;
}

UINT WINAPI D3DXFrameNumNamedMatrices(const D3DXFRAME *root)
{
	UINT count = 0;
	for (const D3DXFRAME *frame = root; frame; frame = frame->pFrameSibling)
		count += (frame->Name != NULL) + D3DXFrameNumNamedMatrices(frame->pFrameFirstChild);
	return count;
}

HRESULT WINAPI D3DXFrameRegisterNamedMatrices(D3DXFRAME *root, ID3DXAnimationController *controller)
{
	if (!root || !controller)
		return D3DERR_INVALIDCALL;
	for (D3DXFRAME *frame = root; frame; frame = frame->pFrameSibling) {
		HRESULT result = D3D_OK;
		if (frame->Name)
			result = controller->lpVtbl->RegisterAnimationOutput(controller, frame->Name, &frame->TransformationMatrix, NULL, NULL, NULL);
		if (SUCCEEDED(result) && frame->pFrameFirstChild)
			result = D3DXFrameRegisterNamedMatrices(frame->pFrameFirstChild, controller);
		if (FAILED(result))
			return result;
	}
	return D3D_OK;
}

typedef struct {
	D3DXVECTOR3 *points;
	DWORD count, room;
} cloud;
