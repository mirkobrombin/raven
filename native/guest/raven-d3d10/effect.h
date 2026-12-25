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

typedef union {
	D3D10_BLEND_DESC blend;
	D3D10_DEPTH_STENCIL_DESC depth;
	D3D10_RASTERIZER_DESC raster;
	D3D10_SAMPLER_DESC sampler;
} state_desc;

/* One state object of the device, made again when a value it takes from a variable has changed. */
typedef struct {
	assignment *assignments;
	UINT assignment_count;
	BOOL changes;
	state_desc desc;
	IUnknown *object;
} state_block;

typedef struct {
	BYTE *data;
	UINT size;
	BOOL changed;
	ID3D10Buffer *own, *given;
	ID3D10ShaderResourceView *own_view, *given_view;
} buffer_data;

struct variable {
	ID3D10EffectVariable iface;
	enum variable_kind kind;
	effect *effect;            /* null for the ones that stand for nothing */
	const char *name, *semantic;
	type *type;
	variable *buffer;          /* the one it lies in */
	UINT offset, flags, bind, annotation_count;
	variable *annotations, *members, *elements;
	BYTE *bytes;               /* of a number, in its buffer or alone */
	/* The things an object variable names: as many as it has elements, or one. */
	union {
		IUnknown **objects;
		const char **texts;
		shader *shaders;
		state_block *states;
		buffer_data *buffer;
	} at;
};

typedef struct {
	ID3D10EffectPass iface;
	effect *effect;
	const char *name;
	UINT annotation_count, assignment_count;
	variable *annotations;
	assignment *assignments;
} pass;

typedef struct {
	ID3D10EffectTechnique iface;
	effect *effect;
	const char *name;
	UINT annotation_count, pass_count;
	variable *annotations;
	pass *passes;
} technique;

typedef struct block {
	struct block *next;
	__attribute__((aligned(16))) BYTE data[];
} block;

struct effect {
	ID3D10Effect iface;
	LONG references;
	ID3D10Device *device;
	block *blocks;
	effect *pool;              /* where the shared variables are, */
	ID3D10EffectPool *shared;  /* and what keeps it */
	BOOL is_pool, optimized;
	BYTE *file;
	UINT buffer_count, variable_count, variable_room, technique_count;
	variable **buffers, **variables;
	technique *techniques;
};

void *keep(effect *self, size_t size);
BOOL same_word(const char *a, const char *b);

/* A variable of an effect or of its pool by the name a shader or an expression gives it, which may be of one element of an array. */
variable *effect_variable(effect *of, const char *name, BOOL buffer, UINT *element);

extern type no_type;
extern const ID3D10EffectTypeVtbl type_methods;
variable *no_variable(enum variable_kind kind);
void variable_init(variable *self, effect *of, enum variable_kind kind, type *type);
HRESULT variable_build(variable *self, effect *of, type *type, BYTE *bytes);
extern const ID3D10EffectPassVtbl pass_methods;
extern const ID3D10EffectTechniqueVtbl technique_methods;
extern technique *const no_technique;
