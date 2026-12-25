/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* What the parts of d3d10.dll share about effects. An effect's types, variables and passes live until the effect goes, in blocks freed
 * together; what the program asks for and is not there answers through objects that are not valid, as the interfaces have it. */
#pragma once

#define CINTERFACE
#define COBJMACROS
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <d3d10_1.h>
#include <d3d10effect.h>
#include <d3d10shader.h>
#include <d3dcompiler.h>
#include <float.h>
#include <stddef.h>
#include <string.h>

#define ALLOC(size) HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, (size))
#define FREE(block) HeapFree(GetProcessHeap(), 0, (block))
#define COUNT(array) (sizeof (array) / sizeof *(array))
#define MIN(a, b) ((a) < (b) ? (a) : (b))
#define MAX(a, b) ((a) > (b) ? (a) : (b))
#define CALL(object, method, ...) (object)->lpVtbl->method(object, ##__VA_ARGS__)

#ifndef D3DERR_INVALIDCALL
#define D3DERR_INVALIDCALL ((HRESULT)0x8876086c)
#endif

typedef struct effect effect;
typedef struct variable variable;
typedef struct type type;

typedef struct {
	const char *name, *semantic;
	UINT offset;
	type *type;
} member;

struct type {
	ID3D10EffectType iface;
	BOOL valid;
	const char *name;
	D3D10_SHADER_VARIABLE_CLASS form;
	D3D10_SHADER_VARIABLE_TYPE kind;
	UINT elements, rows, columns, packed, unpacked, stride, member_count;
	member *members;
	type *element;             /* of one of an array */
};

/* The kinds of variables, one for each interface. */
enum variable_kind {
	KIND_NONE, KIND_BUFFER, KIND_SCALAR, KIND_VECTOR, KIND_MATRIX, KIND_STRING, KIND_RESOURCE, KIND_TARGET, KIND_DEPTH_TARGET, KIND_SHADER, KIND_BLEND,
	KIND_DEPTH, KIND_RASTER, KIND_SAMPLER, KINDS
};

enum stage { STAGE_VERTEX, STAGE_GEOMETRY, STAGE_PIXEL, STAGES };

/* The expressions a value can be computed with when a pass is applied. */
typedef struct expression expression;

enum source { FROM_CONSTANT, FROM_VARIABLE, FROM_ELEMENT, FROM_EXPRESSION };

/* A state given a value: numbers, or an object that is a variable or an element of one. */
typedef struct {
	UINT state, index;
	enum source source;
	const UINT *constant;      /* a count, then a kind and a value for each */
	variable *variable;
	UINT element;
	variable *chooser;         /* the number that chooses the element, */
	expression *expression;    /* or the expression that computes it or the value */
} assignment;

/* What a shader reads and where from: the slots of the device it is to be put in. */
typedef struct {
	D3D10_SHADER_INPUT_TYPE kind;
	UINT slot, count, element;
	variable *variable;
} binding;

typedef struct {
	IUnknown *object;
	enum stage stage;
	BOOL is_inline;
	const BYTE *code;
	UINT size;
	const char *outputs;
	ID3D10Blob *signature;
	binding *bindings;
	UINT binding_count;
} shader;
