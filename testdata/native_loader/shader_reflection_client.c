/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* What the shader compiler's library tells of a shader: its parts, its description, and that of one it compiled itself. */
#include <windows.h>
#include <initguid.h>
#include <d3dcompiler.h>
#include <d3d11shader.h>
#include "measured_lines.h"
#include "reflected_shaders.h"
#include "reflected_code.inc"
#ifndef SHOW_LINES
#include "shader_reflection_answers.inc"
#endif

DEFINE_GUID(own_reflection, 0x8d536ca1, 0x0cca, 0x4956, 0xa8, 0x37, 0x78, 0x69, 0x63, 0x75, 0x55, 0x84);
DEFINE_GUID(older_reflection, 0x0a233719, 0x3960, 0x4578, 0x9d, 0x7c, 0x20, 0x3b, 0x8b, 0x1d, 0x9c, 0xc1);

static pD3DCompile compile;
static HRESULT (WINAPI *reflect)(const void *, SIZE_T, REFIID, void **);
static HRESULT (WINAPI *blob_part)(const void *, SIZE_T, D3D_BLOB_PART, UINT, ID3DBlob **);
static HRESULT (WINAPI *strip)(const void *, SIZE_T, UINT, ID3DBlob **);
static HRESULT (WINAPI *set_blob_part)(const void *, SIZE_T, D3D_BLOB_PART, UINT, const void *, SIZE_T, ID3DBlob **);
static HRESULT (WINAPI *get_part)(const void *, SIZE_T, ID3DBlob **);

/* A container carries the sum of all behind its first five words: MD5, but with the length around the end of the last block. */
static void seal(DWORD *words, UINT size)
{
	struct { ULONG bits[2], sum[4]; BYTE room[88]; } state;
	void (WINAPI *begin)(void *) = (void *)GetProcAddress(LoadLibraryA("advapi32.dll"), "MD5Init");
	void (WINAPI *add)(void *, const void *, UINT) = (void *)GetProcAddress(LoadLibraryA("advapi32.dll"), "MD5Update");
	const BYTE *const from = (const BYTE *)(words + 5);
	const UINT length = size - 20, whole = length & ~63u, left = length & 63;
	BYTE block[128] = {0};
	const UINT bits = length * 8, end = bits >> 2 | 1;
	begin(&state);
	add(&state, from, whole);
	if (left >= 56) {
		memcpy(block, from + whole, left);
		block[left] = 0x80;
		memcpy(block + 64, &bits, 4);
		memcpy(block + 124, &end, 4);
		add(&state, block, 128);
	} else {
		memcpy(block, &bits, 4);
		memcpy(block + 4, from + whole, left);
		block[4 + left] = 0x80;
		memcpy(block + 60, &end, 4);
		add(&state, block, 64);
	}
	memcpy(words + 1, state.sum, 16);
}

/* The places of whole parts, told by the four letters each begins with. */
static void show_container(ID3DBlob *blob)
{
	const DWORD *const words = blob->lpVtbl->GetBufferPointer(blob);
	const UINT size = (UINT)blob->lpVtbl->GetBufferSize(blob);
	note(" size %d", size);
	if (size >= 32 && words[0] == 0x43425844) {
		note(" of %d one %d", words[6], words[5]);
		for (UINT part = 0; part < words[7]; ++part) {
			const DWORD *const own = (const DWORD *)((const BYTE *)words + words[8 + part]);
			char tag[5] = {0};
			memcpy(tag, own, 4);
			note(" %s", tag);
			note(" %d", own[1]);
		}
	} else if (size >= 4)
		note(" starts %x", words[0]);
	blob->lpVtbl->Release(blob);
}

static void parts(int which)
{
	const void *const code = reflected_code + reflected_places[which];
	const SIZE_T size = (reflected_places[which + 1] - reflected_places[which]) * 4;
	static const UINT kinds[] = {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 0x8000, 0x8001, 0x8002, 0x8003, 0x8004, 0xffffffff};
	for (int kind = 0; kind < ARRAYSIZE(kinds); ++kind) {
		ID3DBlob *blob = (ID3DBlob *)1;
		const HRESULT status = blob_part(code, size, kinds[kind], 0, &blob);
		note("part %s %x", reflected_shaders[which].name, kinds[kind]);
		note(" %x %s", (UINT)status, blob == (ID3DBlob *)1 ? "kept" : blob ? "given" : "none");
		if (SUCCEEDED(status) && blob && blob != (ID3DBlob *)1)
			show_container(blob);
		note("\n");
	}
	for (UINT flags = 0; flags < 16; ++flags) {
		ID3DBlob *blob = (ID3DBlob *)1;
		const HRESULT status = strip(code, size, flags, &blob);
		note("strip %s %x", reflected_shaders[which].name, flags);
		note(" %x %s", (UINT)status, blob == (ID3DBlob *)1 ? "kept" : blob ? "given" : "none");
		if (SUCCEEDED(status) && blob && blob != (ID3DBlob *)1)
			show_container(blob);
		note("\n");
	}
}
