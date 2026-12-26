/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* What the parts of the component share: requests to the runtime's compiler, blobs and texts. */
#pragma once

#define CINTERFACE
#define COBJMACROS
#define WIN32_LEAN_AND_MEAN
#undef WINVER
#undef _WIN32_WINNT
#define WINVER 0x0A00
#define _WIN32_WINNT 0x0A00
#include <windows.h>
#include <d3d9.h>
#include <d3dcompiler.h>
#include <d3d11shader.h>
#include <stddef.h>
#include <string.h>

#define ALLOC(size) HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, (size))
#define GROW(block, size) ((block) ? HeapReAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, (block), (size)) : ALLOC(size))
#define FREE(block) HeapFree(GetProcessHeap(), 0, (block))
#define EXPORT __declspec(dllexport)

__declspec(dllimport) void WINAPI RavenTrace(const char *text);
__declspec(dllimport) UINT WINAPI RavenShaderRequest(const void *request, UINT size);
__declspec(dllimport) UINT WINAPI RavenShaderResult(UINT handle, UINT part, void *buffer, UINT capacity);
__declspec(dllimport) void WINAPI RavenShaderRelease(UINT handle);

/* The runtime's request modes and answer states (native/nt/shader_service.cpp). */
enum { MODE_COMPILE, MODE_PREPROCESS, MODE_PART, MODE_STRIP, MODE_SET_PART, MODE_DISASSEMBLE, MODE_LINK, MODE_LIBRARY, MODE_ASSEMBLE, MODE_CHECK };
enum { DONE, FAILED, NEEDS_INCLUDE, INVALID, REFUSED, UNSOUND };
enum { PART_CODE, PART_MESSAGES, PART_INCLUDE, PART_STATUS };

/* Requests: 32-bit words and length-prefixed byte strings. */
typedef struct {
	BYTE *data;
	size_t size, capacity;
	BOOL failed;
} request;

size_t length_of(const char *text);
BOOL same_text(const char *a, const char *b);
HRESULT unimplemented(const char *name);
HRESULT blob_of(const void *data, SIZE_T size, ID3DBlob **out);
HRESULT text_blob(const char *text, size_t length, ID3DBlob **out);
void put(request *out, const void *bytes, size_t size);
void put_word(request *out, UINT value);
void put_bytes(request *out, const void *bytes, size_t size);
void put_text(request *out, const char *text);
UINT send(request *out, UINT *status, UINT *system);
HRESULT answer_part(UINT handle, UINT part, BOOL text, ID3DBlob **out);
