/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Effects of Direct3D 9: parameters, techniques, passes and their states, as a compiled effect holds them. */
#pragma once

#include "shader.h"

/* A handle is one of these, told from the name of one by the mark it starts with. */
#define MARK_SIZE 16
extern const char parameter_mark[MARK_SIZE], technique_mark[MARK_SIZE], pass_mark[MARK_SIZE], block_mark[MARK_SIZE];

struct parameter;
struct program;

/* The value of a parameter, which effects of one pool share. `changed` grows with every value given to any parameter. */
typedef struct {
	LONG references;
	ULONG64 changed;
	__attribute__((aligned(16))) BYTE data[];
} value_block;

/* Bytes of the file: a string, a shader's code, an expression. */
typedef struct {
	const BYTE *data;
	UINT size;
	struct program *program;
} effect_object;

enum state_source { SOURCE_CONSTANT, SOURCE_PARAMETER, SOURCE_EXPRESSION, SOURCE_SELECTOR };

typedef struct {
	UINT operation, index;
	enum state_source source;
	struct parameter *value;
	struct parameter *referenced;
	struct program *program;          /* what the value or the selector is computed by */
} effect_state;

typedef struct {
	UINT count;
	effect_state *states;
} state_list;

typedef struct parameter {
	char mark[MARK_SIZE];
	const char *name, *semantic;
	D3DXPARAMETER_CLASS class;
	D3DXPARAMETER_TYPE type;
	UINT rows, columns, elements, members, flags, bytes, annotation_count;
	void *data;
	struct parameter *children;       /* elements of an array, or members of a structure */
	struct parameter *annotations;
	struct parameter *top;
	value_block *block;               /* of a top parameter */
	state_list *sampler;              /* of a sampler that is no array */
	UINT object;                      /* of a string, texture or shader that is no array */
} parameter;

typedef struct {
	char mark[MARK_SIZE];
	const char *name;
	UINT annotation_count;
	parameter *annotations;
	state_list list;
	ULONG64 applied;
} effect_pass;

typedef struct {
	char mark[MARK_SIZE];
	const char *name;
	UINT annotation_count, pass_count;
	parameter *annotations;
	effect_pass *passes;
	/* The device's states that the technique changes, and the flags of Begin they were gathered for. */
	IDirect3DStateBlock9 *saved;
	DWORD saved_flags;
} effect_technique;

/* Values recorded between BeginParameterBlock and EndParameterBlock. */
typedef struct block_entry {
	struct block_entry *next;
	parameter *target;
	BYTE data[];
} block_entry;

typedef struct parameter_block {
	char mark[MARK_SIZE];
	struct parameter_block *next;
	block_entry *entries;
} parameter_block;

/* The effects of a pool are a list, where a new one looks for the values it shares. */
typedef struct {
	ID3DXEffectPool ID3DXEffectPool_iface;
	LONG references;
	struct effect *effects;
} effect_pool;

typedef struct effect {
	union {
		ID3DXBaseEffect base;
		ID3DXEffect effect;
		ID3DXEffectCompiler compiler;
	} iface;
	LONG references;
	IDirect3DDevice9 *device;
	ID3DXEffectStateManager *manager;
	effect_pool *pool;
	struct effect *next_in_pool;
	BYTE *file;
	UINT file_size, flags;
	char **skipped;                   /* the names of the constants that the program sets by itself */
	UINT skipped_count;
	UINT parameter_count, technique_count, object_count;
	parameter *parameters;
	effect_technique *techniques, *technique;
	effect_object *objects;
	effect_pass *pass;
	BOOL started;
	DWORD begin_flags;
	parameter_block *blocks, *recording;
	D3DMATERIAL9 material;
	D3DLIGHT9 lights[8];
	BOOL material_changed, light_changed[8];
	ID3DXBuffer *text;                /* the preprocessed source of a compiler */
} effect;

/* The file. */
HRESULT load_effect(effect *self, effect_pool *pool);
void unload_effect(effect *self);
void drop_value(const parameter *shape, void *data);
void keep_value(const parameter *shape, void *data, const void *from);
BOOL is_sampler(D3DXPARAMETER_TYPE type);
BOOL is_texture(D3DXPARAMETER_TYPE type);
BOOL is_shader(D3DXPARAMETER_TYPE type);
ULONG64 next_change(void);

/* Handles and values. */
parameter *find_parameter(const effect *self, D3DXHANDLE handle);
parameter *child_named(parameter *list, UINT count, const char *name);
effect_technique *find_technique(const effect *self, D3DXHANDLE handle);
effect_pass *find_pass(const effect *self, D3DXHANDLE handle);
void *writable(effect *self, parameter *target);
const void *pass_shader(const effect *self, const effect_pass *pass, D3DXPARAMETER_TYPE type);
extern const ID3DXBaseEffectVtbl base_methods;
void base_free(effect *self);
/* Fills a new effect from the bytes of its file; one that fails is freed. */
HRESULT start_effect(effect *self, IDirect3DDevice9 *device, const void *file, UINT size, UINT flags, effect_pool *pool, const char *const *skipped,
	UINT count);

/* Shaders and expressions, with the parameters their constants come from. */
struct program *load_program(const effect *self, const BYTE *code, UINT size, BOOL shader);
void free_program(struct program *own);
BOOL program_changed(const struct program *own, ULONG64 since);
BOOL program_uses(const struct program *own, const parameter *wanted);
void evaluate_program(struct program *own, D3DXPARAMETER_TYPE type, UINT count, scalar *out);

HRESULT apply_constants(struct program *own, const state_target *target, BOOL pixel, ULONG64 since);
/* The samplers of a shader, by their order: the parameter and the stage it is for, or nothing after the last. */
const parameter *program_sampler(const struct program *own, UINT index, UINT *stage);

/* The registers of a constant that each number of a parameter goes to: `map` holds, for every number of the registers, one more than its place
 * in the parameter, or 0. */
void map_constant(ID3DXConstantTable *table, D3DXHANDLE handle, UINT *map);
