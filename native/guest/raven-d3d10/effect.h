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

extern const ID3D10EffectConstantBufferVtbl buffer_methods;
extern const ID3D10EffectScalarVariableVtbl scalar_methods;
extern const ID3D10EffectVectorVariableVtbl vector_methods;
extern const ID3D10EffectMatrixVariableVtbl matrix_methods;
extern const ID3D10EffectStringVariableVtbl string_methods;
extern const ID3D10EffectShaderResourceVariableVtbl resource_methods;
extern const ID3D10EffectRenderTargetViewVariableVtbl target_methods;
extern const ID3D10EffectDepthStencilViewVariableVtbl depth_target_methods;
extern const ID3D10EffectShaderVariableVtbl shader_methods;
extern const ID3D10EffectBlendVariableVtbl blend_methods;
extern const ID3D10EffectDepthStencilVariableVtbl depth_methods;
extern const ID3D10EffectRasterizerVariableVtbl raster_methods;
extern const ID3D10EffectSamplerVariableVtbl sampler_methods;

/* The methods every kind of variable has. */
#define VARIABLE_METHODS \
	.IsValid = (void *)variable_valid, .GetType = (void *)variable_type, .GetDesc = (void *)variable_desc, \
	.GetAnnotationByIndex = (void *)variable_annotation, .GetAnnotationByName = (void *)variable_annotation_named, \
	.GetMemberByIndex = (void *)variable_member, .GetMemberByName = (void *)variable_member_named, \
	.GetMemberBySemantic = (void *)variable_member_meant, .GetElement = (void *)variable_element, \
	.GetParentConstantBuffer = (void *)variable_parent, .AsScalar = (void *)as_scalar, .AsVector = (void *)as_vector, .AsMatrix = (void *)as_matrix, \
	.AsString = (void *)as_string, .AsShaderResource = (void *)as_resource, .AsRenderTargetView = (void *)as_target, \
	.AsDepthStencilView = (void *)as_depth_target, .AsConstantBuffer = (void *)as_buffer, .AsShader = (void *)as_shader, .AsBlend = (void *)as_blend, \
	.AsDepthStencil = (void *)as_depth, .AsRasterizer = (void *)as_raster, .AsSampler = (void *)as_sampler, \
	.SetRawValue = (void *)variable_set_raw, .GetRawValue = (void *)variable_get_raw

BOOL WINAPI variable_valid(variable *self);
type *WINAPI variable_type(variable *self);
HRESULT WINAPI variable_desc(variable *self, D3D10_EFFECT_VARIABLE_DESC *out);
variable *WINAPI variable_annotation(variable *self, UINT index);
variable *WINAPI variable_annotation_named(variable *self, const char *name);
variable *WINAPI variable_member(variable *self, UINT index);
variable *WINAPI variable_member_named(variable *self, const char *name);
variable *WINAPI variable_member_meant(variable *self, const char *semantic);
variable *WINAPI variable_element(variable *self, UINT index);
variable *WINAPI variable_parent(variable *self);
variable *WINAPI as_scalar(variable *self);
variable *WINAPI as_vector(variable *self);
variable *WINAPI as_matrix(variable *self);
variable *WINAPI as_string(variable *self);
variable *WINAPI as_resource(variable *self);
variable *WINAPI as_target(variable *self);
variable *WINAPI as_depth_target(variable *self);
variable *WINAPI as_buffer(variable *self);
variable *WINAPI as_shader(variable *self);
variable *WINAPI as_blend(variable *self);
variable *WINAPI as_depth(variable *self);
variable *WINAPI as_raster(variable *self);
variable *WINAPI as_sampler(variable *self);
HRESULT WINAPI variable_set_raw(variable *self, void *data, UINT offset, UINT count);
HRESULT WINAPI variable_get_raw(variable *self, void *data, UINT offset, UINT count);

static inline UINT things_of(const variable *self)
{
	return MAX(self->type->elements, 1);
}

/* The kinds of numbers. */
enum number { NUMBER_FLOAT, NUMBER_INT, NUMBER_UINT, NUMBER_BOOL };
UINT convert_number(UINT value, enum number from, enum number to);
enum number number_of(D3D10_SHADER_VARIABLE_TYPE kind);
void variable_changed(variable *self);

/* Which object of the device each state belongs to, and what it holds. */
enum owner { OWNER_PASS, OWNER_RASTER, OWNER_DEPTH, OWNER_BLEND, OWNER_SAMPLER };
enum pass_state {
	PASS_RASTER, PASS_DEPTH, PASS_BLEND, PASS_TARGET, PASS_DEPTH_TARGET, PASS_MIPS, PASS_VERTEX, PASS_PIXEL, PASS_GEOMETRY, PASS_REFERENCE, PASS_FACTOR, PASS_MASK,
	PASS_STATES
};
void state_defaults(enum variable_kind kind, state_desc *out);
BOOL state_takes_object(UINT state);

/* Whether a state is one of a pass or of a kind of state object, and has a place of that number. */
BOOL state_fits(UINT state, UINT index, enum owner owner);
HRESULT assignment_values(const assignment *from, enum number kind, UINT *out, UINT count);
UINT assignment_element(const assignment *from);
HRESULT state_make(variable *of, state_block *self);
HRESULT buffer_flush(variable *self);
HRESULT shader_make(effect *of, shader *self);

/* A block of a compiled shader or effect, found by its four letters. */
const BYTE *find_part(const void *data, SIZE_T size, const char *name, UINT *length);

/* Expressions, compiled into the same machine the older effects' ones run on. */
expression *expression_open(effect *of, const BYTE *code, UINT size);
HRESULT expression_run(expression *self, UINT *out, UINT count, enum number kind);

HRESULT effect_read(effect *self, const BYTE *data, SIZE_T size);
