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

/* All vertices of the tree, where its frames put them. */
static HRESULT gather(const D3DXFRAME *frame, const D3DXMATRIX *parent, cloud *to)
{
	for (; frame; frame = frame->pFrameSibling) {
		D3DXMATRIX place;
		D3DXMatrixMultiply(&place, &frame->TransformationMatrix, parent);
		for (const D3DXMESHCONTAINER *container = frame->pMeshContainer; container; container = container->pNextMeshContainer) {
			if (container->MeshData.Type != D3DXMESHTYPE_MESH || !container->MeshData.pMesh)
				continue;
			ID3DXBaseMesh *const mesh = (ID3DXBaseMesh *)container->MeshData.pMesh;
			const DWORD count = mesh->lpVtbl->GetNumVertices(mesh), wanted = to->count + count;
			if (wanted > to->room) {
				D3DXVECTOR3 *const more = grow(to->points, (size_t)wanted * 2 * sizeof *more);
				if (!more)
					return E_OUTOFMEMORY;
				to->points = more;
				to->room = wanted * 2;
			}
			D3DXVECTOR3 *const positions = read_positions(mesh);
			if (!positions)
				return E_OUTOFMEMORY;
			D3DXVec3TransformCoordArray(to->points + to->count, sizeof *positions, positions, sizeof *positions, &place, count);
			to->count = wanted;
			FREE(positions);
		}
		const HRESULT result = gather(frame->pFrameFirstChild, &place, to);
		if (FAILED(result))
			return result;
	}
	return D3D_OK;
}

HRESULT WINAPI D3DXFrameCalculateBoundingSphere(const D3DXFRAME *root, D3DXVECTOR3 *center, FLOAT *radius)
{
	cloud all = {0};
	D3DXMATRIX still;
	if (!root || !center || !radius)
		return D3DERR_INVALIDCALL;
	HRESULT result = gather(root, D3DXMatrixIdentity(&still), &all);
	if (SUCCEEDED(result))
		result = all.count ? D3DXComputeBoundingSphere(all.points, all.count, sizeof *all.points, center, radius) : D3DERR_INVALIDCALL;
	FREE(all.points);
	return result;
}
