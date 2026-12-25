/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Meshes of simple solids, each vertex with its position and normal. */
#include "mesh.h"

BOOL start_shape(shape *own, IDirect3DDevice9 *device, UINT faces, UINT vertices)
{
	memset(own, 0, sizeof *own);
	own->result = D3DXCreateMeshFVF(faces, vertices, D3DXMESH_MANAGED, D3DFVF_XYZ | D3DFVF_NORMAL, device, &own->mesh);
	if (SUCCEEDED(own->result) && FAILED(own->result = own->mesh->lpVtbl->LockVertexBuffer(own->mesh, 0, (void **)&own->vertices)))
		own->vertices = NULL;
	if (SUCCEEDED(own->result) && FAILED(own->result = own->mesh->lpVtbl->LockIndexBuffer(own->mesh, 0, (void **)&own->faces)))
		own->faces = NULL;
	return SUCCEEDED(own->result);
}

/* All the faces are of subset 0, which the mesh says of itself; `adjacency` is by the positions. */
HRESULT end_shape(shape *own, ID3DXMesh **out, ID3DXBuffer **adjacency)
{
	const D3DXATTRIBUTERANGE whole = {0, 0, own->mesh ? own->mesh->lpVtbl->GetNumFaces(own->mesh) : 0, 0, own->mesh ? own->mesh->lpVtbl->GetNumVertices(own->mesh) : 0};
	if (own->vertices)
		own->mesh->lpVtbl->UnlockVertexBuffer(own->mesh);
	if (own->faces)
		own->mesh->lpVtbl->UnlockIndexBuffer(own->mesh);
	if (SUCCEEDED(own->result))
		own->result = own->mesh->lpVtbl->SetAttributeTable(own->mesh, &whole, 1);
	if (SUCCEEDED(own->result) && adjacency && SUCCEEDED(own->result = D3DXCreateBuffer(whole.FaceCount * 3 * sizeof(DWORD), adjacency))) {
		own->result = own->mesh->lpVtbl->GenerateAdjacency(own->mesh, 0.00001f, ID3DXBuffer_GetBufferPointer(*adjacency));
		if (FAILED(own->result)) {
			ID3DXBuffer_Release(*adjacency);
			*adjacency = NULL;
		}
	}
	if (SUCCEEDED(own->result))
		*out = own->mesh;
	else if (own->mesh)
		own->mesh->lpVtbl->Release(own->mesh);
	return own->result;
}

void put_face(WORD **at, UINT a, UINT b, UINT c)
{
	(*at)[0] = (WORD)a;
	(*at)[1] = (WORD)b;
	(*at)[2] = (WORD)c;
	*at += 3;
}

HRESULT WINAPI D3DXCreateBox(IDirect3DDevice9 *device, float width, float height, float depth, ID3DXMesh **out, ID3DXBuffer **adjacency)
{
	/* Each side by its normal and the two ways along it, that make corners in the order of the clock seen from outside. */
	static const signed char sides[6][3][3] = {{{-1, 0, 0}, {0, 0, 1}, {0, 1, 0}}, {{0, 1, 0}, {0, 0, 1}, {1, 0, 0}}, {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}},
		{{0, -1, 0}, {1, 0, 0}, {0, 0, 1}}, {{0, 0, 1}, {1, 0, 0}, {0, 1, 0}}, {{0, 0, -1}, {0, 1, 0}, {1, 0, 0}}};
	const float half[3] = {width / 2, height / 2, depth / 2};
	shape own;
	if (!device || !out || width < 0 || height < 0 || depth < 0)
		return D3DERR_INVALIDCALL;
	if (start_shape(&own, device, 12, 24)) {
		WORD *face = own.faces;
		for (UINT side = 0; side < 6; ++side) {
			for (UINT corner = 0; corner < 4; ++corner) {
				shape_vertex *const vertex = &own.vertices[side * 4 + corner];
				const int first = corner == 1 || corner == 2 ? 1 : -1, second = corner >= 2 ? 1 : -1;
				for (UINT axis = 0; axis < 3; ++axis) {
					(&vertex->normal.x)[axis] = sides[side][0][axis];
					(&vertex->place.x)[axis] = (float)(sides[side][0][axis] + first * sides[side][1][axis] + second * sides[side][2][axis]) * half[axis];
				}
			}
			put_face(&face, side * 4, side * 4 + 1, side * 4 + 2);
			put_face(&face, side * 4 + 2, side * 4 + 3, side * 4);
		}
	}
	return end_shape(&own, out, adjacency);
}

HRESULT WINAPI D3DXCreateSphere(IDirect3DDevice9 *device, float radius, UINT slices, UINT stacks, ID3DXMesh **out, ID3DXBuffer **adjacency)
{
	shape own;
	if (!device || !out || radius < 0 || slices < 2 || stacks < 2 || (stacks - 1) > 0xfffe / slices)
		return D3DERR_INVALIDCALL;
	const UINT count = 2 + slices * (stacks - 1);
	if (start_shape(&own, device, 2 * slices * (stacks - 1), count)) {
		WORD *face = own.faces;
		own.vertices[0] = (shape_vertex){{0, 0, radius}, {0, 0, 1}};
		own.vertices[count - 1] = (shape_vertex){{0, 0, -radius}, {0, 0, -1}};
		for (UINT stack = 1; stack < stacks; ++stack)
			for (UINT slice = 0; slice < slices; ++slice) {
				const double down = D3DX_PI * stack / stacks, around = 2 * D3DX_PI * slice / slices;
				shape_vertex *const vertex = &own.vertices[1 + (stack - 1) * slices + slice];
				vertex->normal = (D3DXVECTOR3){sine(down) * sine(around), sine(down) * cosine(around), cosine(down)};
				D3DXVec3Scale(&vertex->place, &vertex->normal, radius);
			}
#define RING(stack, slice) (1 + (stack) * slices + (slice) % slices)
		for (UINT slice = 0; slice < slices; ++slice)
			put_face(&face, 0, RING(0, slice + 1), RING(0, slice));
		for (UINT stack = 0; stack + 2 < stacks; ++stack)
			for (UINT slice = 0; slice < slices; ++slice) {
				put_face(&face, RING(stack, slice), RING(stack, slice + 1), RING(stack + 1, slice));
				put_face(&face, RING(stack, slice + 1), RING(stack + 1, slice + 1), RING(stack + 1, slice));
			}
		for (UINT slice = 0; slice < slices; ++slice)
			put_face(&face, count - 1, RING(stacks - 2, slice), RING(stacks - 2, slice + 1));
#undef RING
	}
	return end_shape(&own, out, adjacency);
}

/* The ends are flat, with vertices of their own. */
HRESULT WINAPI D3DXCreateCylinder(IDirect3DDevice9 *device, float first, float second, float length, UINT slices, UINT stacks, ID3DXMesh **out,
	ID3DXBuffer **adjacency)
{
	shape own;
	if (!device || !out || first < 0 || second < 0 || length < 0 || slices < 2 || stacks < 1 || stacks + 3 > 0xfffe / slices)
		return D3DERR_INVALIDCALL;
	const UINT count = 2 + slices * (stacks + 3);
	if (start_shape(&own, device, 2 * slices * (stacks + 1), count)) {
		WORD *face = own.faces;
		const float slope = length ? (first - second) / length : 0, straight = 1 / root(1 + slope * slope);
		own.vertices[0] = (shape_vertex){{0, 0, -length / 2}, {0, 0, -1}};
		own.vertices[count - 1] = (shape_vertex){{0, 0, length / 2}, {0, 0, 1}};
		for (UINT ring = 0; ring < stacks + 3; ++ring)
			for (UINT slice = 0; slice < slices; ++slice) {
				const UINT level = MIN(MAX(ring, 1) - 1, stacks);
				const double around = 2 * D3DX_PI * slice / slices;
				const float way = (float)level / stacks, radius = first + (second - first) * way, x = sine(around), y = cosine(around);
				shape_vertex *const vertex = &own.vertices[1 + ring * slices + slice];
				vertex->place = (D3DXVECTOR3){radius * x, radius * y, length * way - length / 2};
				vertex->normal = !ring ? (D3DXVECTOR3){0, 0, -1} : ring == stacks + 2 ? (D3DXVECTOR3){0, 0, 1} :
					(D3DXVECTOR3){x * straight, y * straight, slope * straight};
			}
#define RING(ring, slice) (1 + (ring) * slices + (slice) % slices)
		for (UINT slice = 0; slice < slices; ++slice)
			put_face(&face, 0, RING(0, slice), RING(0, slice + 1));
		for (UINT ring = 1; ring <= stacks; ++ring)
			for (UINT slice = 0; slice < slices; ++slice) {
				put_face(&face, RING(ring, slice), RING(ring + 1, slice), RING(ring, slice + 1));
				put_face(&face, RING(ring, slice + 1), RING(ring + 1, slice), RING(ring + 1, slice + 1));
			}
		for (UINT slice = 0; slice < slices; ++slice)
			put_face(&face, count - 1, RING(stacks + 2, slice + 1), RING(stacks + 2, slice));
#undef RING
	}
	return end_shape(&own, out, adjacency);
}

HRESULT WINAPI D3DXCreateTorus(IDirect3DDevice9 *device, float inner, float outer, UINT sides, UINT rings, ID3DXMesh **out, ID3DXBuffer **adjacency)
{
	shape own;
	if (!device || !out || inner < 0 || outer < 0 || sides < 3 || rings < 3 || sides > 0xffff / rings)
		return D3DERR_INVALIDCALL;
	if (start_shape(&own, device, 2 * sides * rings, sides * rings)) {
		WORD *face = own.faces;
		for (UINT ring = 0; ring < rings; ++ring)
			for (UINT side = 0; side < sides; ++side) {
				const double around = 2 * D3DX_PI * ring / rings, along = 2 * D3DX_PI * side / sides;
				const float x = cosine(around), y = sine(around), away = cosine(along), up = sine(along);
				own.vertices[ring * sides + side] = (shape_vertex){{(outer + inner * away) * x, (outer + inner * away) * y, inner * up}, {away * x, away * y, up}};
			}
		for (UINT ring = 0; ring < rings; ++ring)
			for (UINT side = 0; side < sides; ++side) {
				const UINT next = (ring + 1) % rings, over = (side + 1) % sides;
				put_face(&face, next * sides + side, ring * sides + over, ring * sides + side);
				put_face(&face, next * sides + side, next * sides + over, ring * sides + over);
			}
	}
	return end_shape(&own, out, adjacency);
}

HRESULT WINAPI D3DXCreatePolygon(IDirect3DDevice9 *device, float length, UINT sides, ID3DXMesh **out, ID3DXBuffer **adjacency)
{
	shape own;
	if (!device || !out || length < 0 || sides < 3 || sides > 0xfffe)
		return D3DERR_INVALIDCALL;
	if (start_shape(&own, device, sides, sides + 1)) {
		const float radius = length / (2 * sine(D3DX_PI / sides));
		WORD *face = own.faces;
		own.vertices[0] = (shape_vertex){{0, 0, 0}, {0, 0, 1}};
		for (UINT side = 0; side < sides; ++side) {
			const double around = 2 * D3DX_PI * side / sides;
			own.vertices[side + 1] = (shape_vertex){{radius * cosine(around), radius * sine(around), 0}, {0, 0, 1}};
			put_face(&face, 0, side + 1, side + 1 < sides ? side + 2 : 1);
		}
	}
	return end_shape(&own, out, adjacency);
}

/* A teapot turned about its axis from the outline of its body and lid, with a spout and a handle that follow a line. */

typedef struct {
	float across, up;
} outline_point;

static void tube(shape *own, WORD **face, UINT first, const D3DXVECTOR3 *line, const float *radius, UINT count, UINT sides)
{
	for (UINT at = 0; at < count; ++at) {
		D3DXVECTOR3 way = {0, 0, 0}, side;
		const D3DXVECTOR3 out = {0, 0, 1};
		D3DXVec3Subtract(&way, &line[MIN(at + 1, count - 1)], &line[at ? at - 1 : 0]);
		D3DXVec3Cross(&side, &way, &out);
		D3DXVec3Normalize(&side, &side);
		for (UINT part = 0; part < sides; ++part) {
			const double around = 2 * D3DX_PI * part / sides;
			shape_vertex *const vertex = &own->vertices[first + at * sides + part];
			vertex->normal = (D3DXVECTOR3){side.x * cosine(around), side.y * cosine(around), sine(around)};
			D3DXVec3Scale(&vertex->place, &vertex->normal, radius[at]);
			D3DXVec3Add(&vertex->place, &vertex->place, &line[at]);
			if (at + 1 == count)
				continue;
			const UINT a = first + at * sides + part, b = first + at * sides + (part + 1) % sides;
			put_face(face, a, a + sides, b);
			put_face(face, b, a + sides, b + sides);
		}
	}
}

HRESULT WINAPI D3DXCreateTeapot(IDirect3DDevice9 *device, ID3DXMesh **out, ID3DXBuffer **adjacency)
{
	enum { SLICES = 32, SIDES = 12, BEND = 9 };
	static const outline_point outline[] = {{0, -0.70f}, {0.50f, -0.70f}, {0.70f, -0.62f}, {0.86f, -0.42f}, {0.95f, -0.18f}, {0.96f, 0.02f}, {0.90f, 0.24f},
		{0.78f, 0.44f}, {0.68f, 0.52f}, {0.62f, 0.56f}, {0.40f, 0.64f}, {0.18f, 0.70f}, {0.08f, 0.74f}, {0.07f, 0.79f}, {0.13f, 0.86f}, {0.10f, 0.92f}, {0, 0.94f}};
	static const D3DXVECTOR3 spout[BEND] = {{0.80f, -0.28f, 0}, {0.98f, -0.24f, 0}, {1.10f, -0.14f, 0}, {1.18f, 0, 0}, {1.24f, 0.14f, 0}, {1.31f, 0.28f, 0},
		{1.39f, 0.40f, 0}, {1.48f, 0.48f, 0}, {1.55f, 0.52f, 0}},
		handle[BEND] = {{-0.76f, 0.42f, 0}, {-1.02f, 0.44f, 0}, {-1.24f, 0.40f, 0}, {-1.36f, 0.28f, 0}, {-1.38f, 0.12f, 0}, {-1.32f, -0.04f, 0},
		{-1.20f, -0.18f, 0}, {-1.04f, -0.28f, 0}, {-0.86f, -0.34f, 0}};
	static const float narrowing[BEND] = {0.24f, 0.22f, 0.19f, 0.16f, 0.14f, 0.12f, 0.11f, 0.10f, 0.10f},
		even[BEND] = {0.07f, 0.07f, 0.07f, 0.07f, 0.07f, 0.07f, 0.07f, 0.07f, 0.07f};
	const UINT levels = COUNT(outline), body = levels * SLICES, bend = BEND * SIDES;
	shape own;
	if (!device || !out)
		return D3DERR_INVALIDCALL;
	if (start_shape(&own, device, (levels - 2) * SLICES * 2 + 4 * (BEND - 1) * SIDES, body + 2 * bend)) {
		WORD *face = own.faces;
		for (UINT level = 0; level < levels; ++level) {
			const outline_point *const before = &outline[level ? level - 1 : 0], *const after = &outline[MIN(level + 1, levels - 1)];
			const float out_x = after->up - before->up, out_y = before->across - after->across, size = root(out_x * out_x + out_y * out_y);
			for (UINT slice = 0; slice < SLICES; ++slice) {
				const double around = 2 * D3DX_PI * slice / SLICES;
				const float x = cosine(around), z = sine(around);
				own.vertices[level * SLICES + slice] = (shape_vertex){{outline[level].across * x, outline[level].up, outline[level].across * z},
					{x * out_x / size, out_y / size, z * out_x / size}};
				if (level + 1 == levels)
					continue;
				const UINT a = level * SLICES + slice, b = level * SLICES + (slice + 1) % SLICES;
				/* The ends of the outline are points: only one triangle of each pair has a surface there. */
				if (level)
					put_face(&face, a, a + SLICES, b);
				if (level + 2 < levels)
					put_face(&face, b, a + SLICES, b + SLICES);
			}
		}
		tube(&own, &face, body, spout, narrowing, BEND, SIDES);
		tube(&own, &face, body + bend, handle, even, BEND, SIDES);
	}
	return end_shape(&own, out, adjacency);
}
