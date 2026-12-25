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
