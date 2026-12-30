/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
#pragma once
#define COBJMACROS
#define CINTERFACE
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <d3d11.h>
#include <d3d9.h>
#include <GL/gl.h>

#define ALLOC(size) HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, (size))
#define FREE(block) HeapFree(GetProcessHeap(), 0, (block))

/* How OpenGL says a format of Direct3D: the pixels are the same bytes in both. */
typedef struct {
	UINT direct;
	GLenum internal, format, type;
	UINT bytes;
} pixel_format;

/* One rectangle of pixels in memory. */
typedef struct {
	BYTE *bits;
	UINT pitch;
} rows;

typedef struct device device;
typedef struct object object;

/* What an object of Direct3D lends of itself: rows of one picture, a level of one slice, to be read or written. */
typedef struct {
	BOOL (*open)(device *self, object *of);
	void (*close)(object *of);
	/* Takes the pixels from Direct3D before they are read, and gives them to it after they were written. */
	BOOL (*fetch)(object *of);
	BOOL (*store)(object *of);
	BOOL (*map)(object *of, UINT level, UINT slice, BOOL write, rows *out);
	void (*unmap)(object *of, UINT level, UINT slice);
} direct;

struct device {
	const direct *calls;
	IUnknown *given;
	ID3D11Device *eleven;
	ID3D11DeviceContext *context;
	IDirect3DDevice9 *nine;
	LONG objects;
};

struct object {
	device *owner;
	IUnknown *resource, *copy, *between;
	GLenum type, access;
	GLuint name;
	const pixel_format *format;
	UINT width, height, slices, levels, bytes;
	/* The level and the face of a cube the object begins at, where it is not all of its texture. */
	UINT first, face;
	/* The slices lie in one resource of Direct3D, or are resources of their own. */
	BOOL solid, locked;
};

extern const direct direct_nine, direct_eleven;

BOOL gl_ready(void);
BOOL gl_make(const object *of);
/* Finds the size of an object the program made itself, and the internal format of a picture. */
BOOL gl_measure(object *of, GLint *internal);
BOOL gl_take(object *of);
BOOL gl_give(object *of);
