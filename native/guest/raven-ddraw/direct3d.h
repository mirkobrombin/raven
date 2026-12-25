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

extern const void *const space_tables[DEVICE_COUNT];
HRESULT space_query(draw *from, REFIID iid, void **out);
BOOL known_device(REFIID id);
BOOL is_hardware(REFIID id);
HRESULT make_device(draw *owner, REFIID kind, surface *target, int version, void **out);
void describe_device(draw *owner, REFIID kind, D3DDEVICEDESC7 *out);
/* The description in the size the program's version of the structure has. */
HRESULT clear_device(device *self, DWORD count, const D3DRECT *parts, DWORD flags, D3DCOLOR color, float z, DWORD stencil);
void apply_light_state(device *self, DWORD state, DWORD value);
/* Gives the devices drawing with a material what it now is. */
void material_changed(DWORD name);
HRESULT describe_old_device(draw *owner, REFIID kind, D3DDEVICEDESC *out);
HRESULT each_texture_format(BOOL hardware, BOOL (*tell)(void *context, DDPIXELFORMAT *format), void *context);

/* ---- states ---- */

/* Whether a state has a value to tell. Those of the versions before are refused by the seventh; of the numbers that name none all bits are told. */
typedef enum { STATE_KNOWN, STATE_REFUSED, STATE_UNKNOWN } state_answer;
state_answer state_kind(const device *self, DWORD state);
void first_settings(device *self);
void drop_settings(settings *from);
void set_render(device *self, DWORD state, DWORD value);
void set_stage(device *self, DWORD stage, DWORD state, DWORD value);
void set_texture(device *self, DWORD stage, surface *texture);
void set_transform(device *self, DWORD state, const D3DMATRIX *matrix);
void set_view(device *self, const D3DVIEWPORT7 *about);
void set_material(device *self, const D3DMATERIAL7 *about);
void set_plane(device *self, DWORD index, const float *plane);
void set_lamp(device *self, DWORD index, const D3DLIGHT7 *about);
void set_lamp_on(device *self, DWORD index, BOOL on);
void multiply(D3DMATRIX *out, const D3DMATRIX *left, const D3DMATRIX *right);
/* Makes the card draw as this device is set. */
BOOL use_device(device *self, BOOL lit);

HRESULT begin_block(device *self);
HRESULT end_block(device *self, DWORD *name);
HRESULT make_block(device *self, DWORD kind, DWORD *name);
HRESULT apply_block(device *self, DWORD name);
HRESULT capture_block(device *self, DWORD name);
HRESULT delete_block(device *self, DWORD name);
void drop_blocks(device *self);

/* ---- vertices ---- */

DWORD vertex_size(DWORD format);
HRESULT draw_vertices(device *self, DWORD kind, DWORD format, const void *vertices, DWORD count, const WORD *indices, DWORD index_count, BOOL lit);
void *gather_vertices(DWORD format, const D3DDRAWPRIMITIVESTRIDEDDATA *from, DWORD count);

/* A buffer of vertices: memory of the program's, which is handed to the card when it is drawn. */
typedef struct {
	face faces[2];
	LONG held;
	draw *owner;
	D3DVERTEXBUFFERDESC about;
	DWORD size;
	BYTE *bytes;
	LONG locked;
} vertex_buffer;

vertex_buffer *buffer_of(void *face);
HRESULT make_buffer(draw *owner, const D3DVERTEXBUFFERDESC *about, int version, void **out);

/* A vertex after the matrices: its place before the division, and the colours the lights give it. */
typedef struct {
	float x, y, z, w;
	DWORD diffuse, specular;
	float u, v;
} lit_vertex;

/* The sides of the view a vertex lies beyond. */
DWORD clip_flags(const lit_vertex *from);
enum { WORK_TRANSFORM = 1, WORK_LIGHT = 2 };
void work_vertices(device *self, int what, DWORD format, const BYTE *from, DWORD count, lit_vertex *out);
/* The place on the screen, as pretransformed vertices have it. */
void place_vertex(const device *self, const lit_vertex *from, float *out);

/* ---- objects of the versions before the seventh ---- */

typedef struct {
	face faces[3];
	LONG held;
	D3DMATERIAL about;
	DWORD name;
} material;

typedef struct light {
	face face;
	D3DLIGHT2 about;
	view *on;
	struct light *next;
} light;

struct view {
	face face;
	device *on;
	view *next;
	light *lights;
	D3DVIEWPORT2 about;
	/* Set by the first structure, whose scale stands for the volume of the second. */
	BOOL old, set;
	D3DVIEWPORT first;
	DWORD background;
	surface *depth;
};

HRESULT make_material(int version, void **out);
HRESULT make_light(void **out);
HRESULT make_view(void **out);
view *view_of(void *face);
void use_view(device *self, view *with);
void leave_view(view *from);
/* The volume a viewport of the old versions shows, as a matrix after the projection. */
void view_volume(const view *from, D3DMATRIX *out);
void use_material(device *self, DWORD name);
HRESULT make_commands(device *self, D3DEXECUTEBUFFERDESC *about, void **out);
HRESULT run_commands(device *self, void *buffer, view *with);
HRESULT texture_query(surface *from, REFIID iid, void **out);
HRESULT load_texture(surface *to, surface *from);
HRESULT load_part(surface *to, const POINT *place, surface *from, const RECT *part);
