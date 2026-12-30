/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* Objects of OpenGL as OpenCL shares them: their bytes pass through memory of the component, with the calls WGL_NV_DX_interop uses. */
#include "../raven-dxinterop/interop.h"
#include <GL/glext.h>
#include "clinterop.h"

struct drawing {
	/* First, so that what the shared calls are given is the drawing too. */
	object of;
	UINT kind, target;
};

static BOOL map_bits(object *of, UINT level, UINT slice, BOOL write, rows *out)
{
	const UINT pitch = of->format ? of->width * of->format->bytes : 0;
	(void)level;
	(void)write;
	out->bits = (BYTE *)of->copy + (SIZE_T)pitch * of->height * slice;
	out->pitch = pitch;
	return TRUE;
}

static void unmap_bits(object *of, UINT level, UINT slice)
{
	(void)of;
	(void)level;
	(void)slice;
}

static const direct bits_calls = {NULL, NULL, NULL, NULL, map_bits, unmap_bits};
static device bits = {&bits_calls};

/* The internal formats the specification has an image for, and how their pixels lie in one. */
static const struct {
	pixel_format drawn;
	image_format computed;
} formats[] = {
#define FORMAT(internal, format, type, order, channel, bytes) {{0, internal, format, type, bytes}, {order, channel}}
	FORMAT(GL_RGBA8, GL_RGBA, GL_UNSIGNED_BYTE, ORDER_RGBA, UNORM8, 4), FORMAT(GL_RGBA, GL_RGBA, GL_UNSIGNED_BYTE, ORDER_RGBA, UNORM8, 4),
	FORMAT(GL_SRGB8_ALPHA8, GL_RGBA, GL_UNSIGNED_BYTE, ORDER_SRGBA, UNORM8, 4), FORMAT(GL_RGBA8I, GL_RGBA_INTEGER, GL_BYTE, ORDER_RGBA, SIGNED8, 4),
	FORMAT(GL_RGBA16I, GL_RGBA_INTEGER, GL_SHORT, ORDER_RGBA, SIGNED16, 8), FORMAT(GL_RGBA32I, GL_RGBA_INTEGER, GL_INT, ORDER_RGBA, SIGNED32, 16),
	FORMAT(GL_RGBA8UI, GL_RGBA_INTEGER, GL_UNSIGNED_BYTE, ORDER_RGBA, UNSIGNED8, 4),
	FORMAT(GL_RGBA16UI, GL_RGBA_INTEGER, GL_UNSIGNED_SHORT, ORDER_RGBA, UNSIGNED16, 8),
	FORMAT(GL_RGBA32UI, GL_RGBA_INTEGER, GL_UNSIGNED_INT, ORDER_RGBA, UNSIGNED32, 16), FORMAT(GL_RGBA8_SNORM, GL_RGBA, GL_BYTE, ORDER_RGBA, SNORM8, 4),
	FORMAT(GL_RGBA16, GL_RGBA, GL_UNSIGNED_SHORT, ORDER_RGBA, UNORM16, 8), FORMAT(GL_RGBA16_SNORM, GL_RGBA, GL_SHORT, ORDER_RGBA, SNORM16, 8),
	FORMAT(GL_RGBA16F, GL_RGBA, GL_HALF_FLOAT, ORDER_RGBA, HALF, 8), FORMAT(GL_RGBA32F, GL_RGBA, GL_FLOAT, ORDER_RGBA, FLOAT32, 16),
	FORMAT(GL_R8, GL_RED, GL_UNSIGNED_BYTE, ORDER_R, UNORM8, 1), FORMAT(GL_R8_SNORM, GL_RED, GL_BYTE, ORDER_R, SNORM8, 1),
	FORMAT(GL_R16, GL_RED, GL_UNSIGNED_SHORT, ORDER_R, UNORM16, 2), FORMAT(GL_R16_SNORM, GL_RED, GL_SHORT, ORDER_R, SNORM16, 2),
	FORMAT(GL_R16F, GL_RED, GL_HALF_FLOAT, ORDER_R, HALF, 2), FORMAT(GL_R32F, GL_RED, GL_FLOAT, ORDER_R, FLOAT32, 4),
	FORMAT(GL_R8I, GL_RED_INTEGER, GL_BYTE, ORDER_R, SIGNED8, 1), FORMAT(GL_R16I, GL_RED_INTEGER, GL_SHORT, ORDER_R, SIGNED16, 2),
	FORMAT(GL_R32I, GL_RED_INTEGER, GL_INT, ORDER_R, SIGNED32, 4), FORMAT(GL_R8UI, GL_RED_INTEGER, GL_UNSIGNED_BYTE, ORDER_R, UNSIGNED8, 1),
	FORMAT(GL_R16UI, GL_RED_INTEGER, GL_UNSIGNED_SHORT, ORDER_R, UNSIGNED16, 2), FORMAT(GL_R32UI, GL_RED_INTEGER, GL_UNSIGNED_INT, ORDER_R, UNSIGNED32, 4),
	FORMAT(GL_RG8, GL_RG, GL_UNSIGNED_BYTE, ORDER_RG, UNORM8, 2), FORMAT(GL_RG8_SNORM, GL_RG, GL_BYTE, ORDER_RG, SNORM8, 2),
	FORMAT(GL_RG16, GL_RG, GL_UNSIGNED_SHORT, ORDER_RG, UNORM16, 4), FORMAT(GL_RG16_SNORM, GL_RG, GL_SHORT, ORDER_RG, SNORM16, 4),
	FORMAT(GL_RG16F, GL_RG, GL_HALF_FLOAT, ORDER_RG, HALF, 4), FORMAT(GL_RG32F, GL_RG, GL_FLOAT, ORDER_RG, FLOAT32, 8),
	FORMAT(GL_RG8I, GL_RG_INTEGER, GL_BYTE, ORDER_RG, SIGNED8, 2), FORMAT(GL_RG16I, GL_RG_INTEGER, GL_SHORT, ORDER_RG, SIGNED16, 4),
	FORMAT(GL_RG32I, GL_RG_INTEGER, GL_INT, ORDER_RG, SIGNED32, 8), FORMAT(GL_RG8UI, GL_RG_INTEGER, GL_UNSIGNED_BYTE, ORDER_RG, UNSIGNED8, 2),
	FORMAT(GL_RG16UI, GL_RG_INTEGER, GL_UNSIGNED_SHORT, ORDER_RG, UNSIGNED16, 4), FORMAT(GL_RG32UI, GL_RG_INTEGER, GL_UNSIGNED_INT, ORDER_RG, UNSIGNED32, 8),
#undef FORMAT
};

/* ---- the context the calls run in ---- */

/* Works in the program's context where it is current. Elsewhere one of the component's own reaches the same objects. */
BOOL enter_drawing(drawing_home *home)
{
	home->before = wglGetCurrentContext();
	home->before_dc = wglGetCurrentDC();
	if (home->before != home->given) {
		if (!home->own && (!(home->own = wglCreateContext(home->dc)) || !wglShareLists(home->given, home->own))) {
			if (home->own)
				wglDeleteContext(home->own);
			home->own = NULL;
			return FALSE;
		}
		if (!wglMakeCurrent(home->dc, home->own))
			return FALSE;
	}
	if (gl_ready())
		return TRUE;
	leave_drawing(home);
	return FALSE;
}

void leave_drawing(drawing_home *home)
{
	if (home->before == home->given)
		return;
	/* The other contexts see what was written once it is done. */
	glFinish();
	wglMakeCurrent(home->before_dc, home->before);
}

void close_drawing_home(drawing_home *home)
{
	if (home->own)
		wglDeleteContext(home->own);
	home->own = NULL;
}

/* The maker of the card the context draws with, by its name; 0 for one unknown. */
UINT drawing_vendor(BOOL *software)
{
	static const struct {
		const char *name;
		UINT vendor;
	} makers[] = {{"NVIDIA", 0x10de}, {"nouveau", 0x10de}, {"AMD", 0x1002}, {"ATI", 0x1002}, {"Radeon", 0x1002}, {"Intel", 0x8086}};
	const char *const texts[] = {(const char *)glGetString(GL_VENDOR), (const char *)glGetString(GL_RENDERER)};
	UINT text, index;
	*software = holds_text(texts[1], "llvmpipe") || holds_text(texts[1], "softpipe") || holds_text(texts[1], "GDI Generic");
	for (text = 0; text < ARRAYSIZE(texts); ++text)
		for (index = 0; index < ARRAYSIZE(makers); ++index)
			if (holds_text(texts[text], makers[index].name))
				return makers[index].vendor;
	return 0;
}

/* ---- objects ---- */

static int choose_target(drawing *self, UINT target)
{
	object *const of = &self->of;
	of->type = target;
	switch (target) {
	case GL_NONE: self->kind = 0x2000; return 0;
	case GL_RENDERBUFFER: self->kind = 0x2003; return 0;
	case GL_TEXTURE_2D: case GL_TEXTURE_RECTANGLE: self->kind = 0x2001; return 0;
	case GL_TEXTURE_3D: self->kind = 0x2002; return 0;
	case GL_TEXTURE_2D_ARRAY: self->kind = 0x200e; return 0;
	case GL_TEXTURE_1D: case GL_TEXTURE_1D_ARRAY: case GL_TEXTURE_BUFFER: return INVALID_OPERATION;
	}
	if (target < GL_TEXTURE_CUBE_MAP_POSITIVE_X || target > GL_TEXTURE_CUBE_MAP_NEGATIVE_Z)
		return INVALID_VALUE;
	of->type = GL_TEXTURE_CUBE_MAP;
	of->face = target - GL_TEXTURE_CUBE_MAP_POSITIVE_X;
	self->kind = 0x2001;
	return 0;
}

int open_drawing(UINT target, int level, UINT name, drawing **out, image_format *format, SIZE_T region[3])
{
	drawing *const self = ALLOC(sizeof *self);
	object *const of = &self->of;
	GLint internal = 0;
	SIZE_T size;
	UINT index;
	int status;
	if (!self)
		return OUT_OF_HOST_MEMORY;
	*out = self;
	of->owner = &bits;
	of->name = name;
	self->target = target;
	if ((status = choose_target(self, target)))
		return status;
	if (level < 0 || level > 30)
		return INVALID_MIP_LEVEL;
	of->first = (UINT)level;
	if (!gl_measure(of, &internal))
		return INVALID_GL_OBJECT;
	if (of->type == GL_NONE)
		region[0] = size = of->bytes;
	else {
		for (index = 0; index < ARRAYSIZE(formats) && formats[index].drawn.internal != (GLenum)internal; ++index)
			;
		if (index == ARRAYSIZE(formats))
			return INVALID_FORMAT_DESCRIPTOR;
		of->format = &formats[index].drawn;
		*format = formats[index].computed;
		region[0] = of->width;
		region[1] = of->height;
		region[2] = of->slices;
		size = region[0] * region[1] * region[2] * of->format->bytes;
	}
	return (of->copy = ALLOC(size)) ? 0 : OUT_OF_HOST_MEMORY;
}

void close_drawing(drawing *self)
{
	if (self->of.copy)
		FREE(self->of.copy);
	FREE(self);
}

/* The object's bytes, tightly packed, after OpenGL gave them. */
void *fetch_drawing(drawing *self) { return gl_give(&self->of) ? self->of.copy : NULL; }
void *drawing_bits(const drawing *self) { return self->of.copy; }
BOOL store_drawing(drawing *self) { return gl_take(&self->of); }

void describe_drawing(const drawing *self, UINT *kind, UINT *name, UINT *target, UINT *level)
{
	*kind = self->kind;
	*name = self->of.name;
	*target = self->target;
	*level = self->of.first;
}

UINT drawing_pixel(const drawing *self) { return self->of.format ? self->of.format->bytes : 1; }
