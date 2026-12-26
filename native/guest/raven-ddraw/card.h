/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 *
 * The graphics card as DirectDraw and the old Direct3D use it, through Direct3D 9. The headers of the two name the same types differently, so
 * this one has plain types only; the numbers of states and formats are those of Direct3D 9. */
#pragma once
#include <windows.h>

typedef struct card card;
typedef struct image image;

typedef enum { IMAGE_TARGET, IMAGE_DEPTH, IMAGE_STENCIL, IMAGE_TEXTURE } image_kind;
/* What a texture's texels are made of on the card. */
typedef enum { TEXELS_COLOR, TEXELS_DXT1, TEXELS_DXT2, TEXELS_DXT3, TEXELS_DXT4, TEXELS_DXT5, TEXELS_BUMP } texels;

card *card_open(HWND window);
void card_close(card *self);
/* The limits and abilities, which answer the questions of the older versions too. */
typedef struct {
	DWORD misc, raster, z_compare, source_blend, target_blend, alpha_compare, shade, texture, filter, address;
	DWORD texture_side, repeat, aspect, anisotropy, stencil, vertex, operations, stages, textures, lights, planes, matrices, processing;
	float w;
} card_abilities;
void card_ask(card *self, card_abilities *out);

image *image_make(card *self, image_kind kind, texels made_of, int width, int height, int levels, BOOL cube);
void image_drop(image *from);
void image_upload(image *to, int side, int level, const void *bits, int pitch, int rows);
/* Reads a target as 32-bit colours. */
BOOL image_download(image *from, DWORD *out, int pitch);
BOOL image_fill(image *to, const RECT *part, DWORD color);
void image_clear(image *depth, const RECT *part, float value);
/* Draws a part of a texture on a part of a target. Texels whose alpha is 0 are left out when `keyed`. */
BOOL image_copy(image *to, const RECT *target, const RECT *clip, image *from, const float source[4], BOOL keyed, BOOL smooth);
BOOL image_show(image *from, HWND window, const RECT *part, const RECT *place);

/* States are kept by whoever draws; the copies and fills above leave them as they were. */
void card_target(card *self, image *target, image *depth);
void card_state(card *self, DWORD state, DWORD value);
void card_stage(card *self, DWORD stage, DWORD state, DWORD value);
void card_sampler(card *self, DWORD stage, DWORD state, DWORD value);
void card_texture(card *self, DWORD stage, image *texture);
void card_transform(card *self, DWORD state, const float *matrix);
void card_viewport(card *self, int left, int top, int width, int height, float near_z, float far_z);
void card_plane(card *self, DWORD index, const float *plane);
/* The light and the material as Direct3D 9 lays them out, which the seventh version has in the same order. */
void card_light(card *self, DWORD index, const void *light);
void card_light_on(card *self, DWORD index, BOOL on);
void card_material(card *self, const void *material);
void card_clear(card *self, DWORD count, const RECT *parts, DWORD flags, DWORD color, float z, DWORD stencil);
/* With no indices, the vertices in their order. */
HRESULT card_draw(card *self, DWORD kind, DWORD format, const void *vertices, DWORD stride, DWORD vertex_count, const WORD *indices, DWORD index_count);
