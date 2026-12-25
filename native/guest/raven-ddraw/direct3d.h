/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 *
 * Direct3D up to its seventh version: it draws on the surfaces of DirectDraw, through the card. */
#pragma once
#include "directdraw.h"
#include <d3d.h>

/* The versions of the device: the first draws from buffers of commands, the others have functions to draw with. */
enum { DEVICE_1, DEVICE_2, DEVICE_3, DEVICE_7, DEVICE_COUNT };
enum { STAGES = 8, CLIP_PLANES = 6, STATES = 160, STAGE_STATES = 25, TRANSFORMS = 24 };

typedef struct device device;
typedef struct view view;

/* ---- numbers that name objects, as the old versions have them ---- */

typedef enum { NAMED_NOTHING, NAMED_TEXTURE, NAMED_MATERIAL, NAMED_MATRIX } named_kind;
DWORD name_object(named_kind kind, void *what);
void *named_object(DWORD name, named_kind kind);
void forget_name(DWORD name);
void forget_object(const void *what);
void swap_textures(const void *a, const void *b);

/* ---- what is set on a device ---- */

typedef struct {
	BOOL set, on;
	D3DLIGHT7 about;
} lamp;

typedef struct {
	DWORD render[STATES], stage[STAGES][STAGE_STATES];
	surface *textures[STAGES];
	D3DMATRIX transforms[TRANSFORMS];
	D3DVIEWPORT7 view;
	D3DMATERIAL7 material;
	float planes[CLIP_PLANES][4];
	lamp *lamps;
	DWORD lamp_count;
	/* The textures are held as the seventh version holds them, by the interface a program sees them with. */
	BOOL by_face;
	/* How a texture goes on beyond its sides, by the last of the states that said so: the one for both sides leaves the two others as they read. */
	DWORD around[STAGES][2];
} settings;

/* Which of the settings a block of states holds. */
typedef struct {
	BYTE render[STATES], stage[STAGES][STAGE_STATES], textures[STAGES], transforms[TRANSFORMS], view, material, planes[CLIP_PLANES];
	BYTE *lamps, *lamps_on;
	DWORD lamp_count;
} marks;

typedef struct block {
	struct block *next;
	DWORD name;
	settings values;
	marks held;
} block;

struct device {
	/* What the versions before the seventh read back as states of light. */
	DWORD light_states[9];
	face faces[DEVICE_COUNT];
	LONG held;
	int version;
	GUID kind;
	draw *owner;
	surface *target, *depth;
	settings now;
	/* While states are recorded they go into a block alone. */
	block *recording, *blocks;
	DWORD block_names;
	view *views, *current;
	DWORD material;
	/* The matrices of the first version that stand for the transforms, by their numbers. */
	DWORD matrices[TRANSFORMS];
	device *next;
	BOOL in_scene;
	D3DCLIPSTATUS clipped;
	D3DSTATS drawn;
	/* The vertices given one by one between Begin and End. */
	struct {
		DWORD kind, format, count, room, index_count, index_room;
		BYTE *vertices;
		WORD *indices;
		BOOL open, indexed;
	} loose;
};
