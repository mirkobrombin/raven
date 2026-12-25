/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* What shaders, constant tables and effects share. */
#pragma once

#include "d3dx.h"

#define TABLE_TAG MAKEFOURCC('C', 'T', 'A', 'B')

/* A text to compile, with its name and the way to what it includes. The own parts are freed with it. */
typedef struct {
	const void *text;
	SIZE_T size;
	const char *name;
	ID3DXInclude *include;
	void *own_text;
	char *own_name;
} source_text;

HRESULT open_source(const WCHAR *path, HMODULE module, const void *resource, BOOL wide, source_text *out);
void close_source(source_text *source);
HRESULT compile_source(const source_text *from, const D3DXMACRO *defines, ID3DXInclude *include, const char *entry, const char *target, DWORD flags,
	ID3DXBuffer **code, ID3DXBuffer **errors);

HRESULT preprocess_source(const source_text *from, const D3DXMACRO *defines, ID3DXInclude *include, ID3DXBuffer **text, ID3DXBuffer **errors);
HRESULT disassemble(const void *code, UINT size, ID3DXBuffer **out);

/* Each call exists for a text in memory, a file and a resource, the last two by names of both kinds. */
#define FROM_TEXTS(name, call, parameters, arguments) \
	HRESULT WINAPI name(const char *source_bytes, UINT size, PARAMETERS parameters) \
	{ \
		const source_text source = {source_bytes, size, NULL, NULL, NULL, NULL}; \
		return source_bytes ? call(&source, ARGUMENTS arguments) : D3DERR_INVALIDCALL; \
	} \
	HRESULT WINAPI name##FromFileW(const WCHAR *path, PARAMETERS parameters) \
	{ \
		source_text source; \
		HRESULT result = path ? open_source(path, NULL, NULL, TRUE, &source) : D3DERR_INVALIDCALL; \
		if (FAILED(result)) \
			return result; \
		result = call(&source, ARGUMENTS arguments); \
		close_source(&source); \
		return result; \
	} \
	HRESULT WINAPI name##FromFileA(const char *path, PARAMETERS parameters) \
	{ \
		WCHAR *const wide = path ? wide_text(path) : NULL; \
		const HRESULT result = wide ? name##FromFileW(wide, ARGUMENTS arguments) : D3DERR_INVALIDCALL; \
		FREE(wide); \
		return result; \
	} \
	HRESULT WINAPI name##FromResourceW(HMODULE module, const WCHAR *resource, PARAMETERS parameters) \
	{ \
		source_text source; \
		const HRESULT result = open_source(NULL, module, resource, TRUE, &source); \
		return SUCCEEDED(result) ? call(&source, ARGUMENTS arguments) : result; \
	} \
	HRESULT WINAPI name##FromResourceA(HMODULE module, const char *resource, PARAMETERS parameters) \
	{ \
		source_text source; \
		const HRESULT result = open_source(NULL, module, resource, FALSE, &source); \
		return SUCCEEDED(result) ? call(&source, ARGUMENTS arguments) : result; \
	}
#define PARAMETERS(...) __VA_ARGS__
#define ARGUMENTS(...) __VA_ARGS__

/* Values a program gives: numbers one after the other, vectors or matrices. The numbers of `VALUES_OWN` are of the kind of what they are given to. */
enum values_kind { VALUES_OWN, VALUES_BOOL, VALUES_INT, VALUES_FLOAT, VALUES_VECTOR, VALUES_MATRIX, VALUES_TRANSPOSED };

typedef struct {
	enum values_kind kind;
	const void *data;
	const D3DXMATRIX *const *pointers;  /* of matrices, when each lies on its own */
	UINT count;                         /* of numbers, vectors or matrices */
} given_values;

typedef union {
	float number;
	INT whole;
	BOOL truth;
	DWORD bits;
} scalar;

/* One number of what is given: `flat` counts numbers, `element` elements of an array. */
BOOL take_value(const given_values *from, UINT flat, UINT element, UINT row, UINT column, UINT rows, D3DXPARAMETER_TYPE own, D3DXPARAMETER_TYPE as, scalar *out);
scalar convert_scalar(scalar value, D3DXPARAMETER_TYPE from, D3DXPARAMETER_TYPE to);

HRESULT read_table(const void *data, UINT size, ID3DXConstantTable **out);

/* Where states and constants go: the program's own manager when there is one, or the device. */
typedef struct {
	IDirect3DDevice9 *device;
	ID3DXEffectStateManager *manager;
} state_target;

/* Registers that follow each other go there together. */
typedef struct {
	state_target target;
	BOOL pixel;
	D3DXREGISTER_SET set;
	UINT first, count;
	DWORD data[256][4];
	HRESULT result;
} register_run;

void put_register(register_run *run, D3DXREGISTER_SET set, UINT index, const DWORD *values);
void send_registers(register_run *run);
