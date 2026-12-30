/* SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Mirko Brombin
 * See LICENSES/MIT.txt.
 */
/* The side of OpenGL. Its calls work on what the program has bound, so each step here puts back the bindings and the state it changed. */
#include "interop.h"
#include <GL/glext.h>

static struct {
	PFNGLBINDBUFFERPROC bind_buffer;
	PFNGLBUFFERDATAPROC buffer_data;
	PFNGLBUFFERSUBDATAPROC buffer_part;
	PFNGLGETBUFFERSUBDATAPROC read_buffer;
	PFNGLTEXIMAGE3DPROC image_solid;
	PFNGLTEXSUBIMAGE3DPROC part_solid;
	PFNGLGENFRAMEBUFFERSPROC make_frames;
	PFNGLDELETEFRAMEBUFFERSPROC delete_frames;
	PFNGLBINDFRAMEBUFFERPROC bind_frame;
	PFNGLCHECKFRAMEBUFFERSTATUSPROC frame_status;
	PFNGLFRAMEBUFFERTEXTURE2DPROC frame_flat;
	PFNGLFRAMEBUFFERTEXTURELAYERPROC frame_layer;
	PFNGLFRAMEBUFFERRENDERBUFFERPROC frame_render;
	PFNGLBLITFRAMEBUFFERPROC blit;
	PFNGLBINDRENDERBUFFERPROC bind_render;
	PFNGLRENDERBUFFERSTORAGEPROC render_storage;
	PFNGLISBUFFERPROC is_buffer;
	PFNGLGETBUFFERPARAMETERIVPROC ask_buffer;
	PFNGLISRENDERBUFFERPROC is_render;
	PFNGLGETRENDERBUFFERPARAMETERIVPROC ask_render;
} gl;

BOOL gl_ready(void)
{
	static const char *const names[] = {"glBindBuffer", "glBufferData", "glBufferSubData", "glGetBufferSubData", "glTexImage3D", "glTexSubImage3D",
		"glGenFramebuffers", "glDeleteFramebuffers", "glBindFramebuffer", "glCheckFramebufferStatus", "glFramebufferTexture2D",
		"glFramebufferTextureLayer", "glFramebufferRenderbuffer", "glBlitFramebuffer", "glBindRenderbuffer", "glRenderbufferStorage",
		"glIsBuffer", "glGetBufferParameteriv", "glIsRenderbuffer", "glGetRenderbufferParameteriv"};
	PROC *const calls = (PROC *)&gl;
	UINT index;
	C_ASSERT(sizeof gl == sizeof names);
	/* The runtime has one address for a function, whatever the context. */
	if (calls[ARRAYSIZE(names) - 1])
		return TRUE;
	for (index = 0; index < ARRAYSIZE(names); ++index)
		if (!(calls[index] = wglGetProcAddress(names[index])))
			return FALSE;
	return TRUE;
}

static const GLenum kept_names[] = {GL_UNPACK_ALIGNMENT, GL_UNPACK_ROW_LENGTH, GL_UNPACK_SKIP_ROWS, GL_UNPACK_SKIP_PIXELS, GL_UNPACK_IMAGE_HEIGHT,
	GL_UNPACK_SKIP_IMAGES, GL_UNPACK_SWAP_BYTES, GL_PACK_ALIGNMENT, GL_PACK_ROW_LENGTH, GL_PACK_SKIP_ROWS, GL_PACK_SKIP_PIXELS, GL_PACK_IMAGE_HEIGHT,
	GL_PACK_SKIP_IMAGES, GL_PACK_SWAP_BYTES};

typedef struct {
	GLint stores[ARRAYSIZE(kept_names)];
	GLint unpack, pack, buffer, read_frame, draw_frame, texture, render;
	GLenum target, bound;
	GLboolean scissor, linear;
} state;

/* What the texture is bound to, and the query of that binding. */
static GLenum binding_of(GLenum target)
{
	switch (target) {
	case GL_TEXTURE_2D: return GL_TEXTURE_BINDING_2D;
	case GL_TEXTURE_RECTANGLE: return GL_TEXTURE_BINDING_RECTANGLE;
	case GL_TEXTURE_3D: return GL_TEXTURE_BINDING_3D;
	case GL_TEXTURE_2D_ARRAY: return GL_TEXTURE_BINDING_2D_ARRAY;
	case GL_TEXTURE_CUBE_MAP: return GL_TEXTURE_BINDING_CUBE_MAP;
	}
	return 0;
}

static void keep(state *now, GLenum type)
{
	UINT index;
	for (index = 0; index < ARRAYSIZE(kept_names); ++index) {
		const GLenum name = kept_names[index];
		glGetIntegerv(name, &now->stores[index]);
		glPixelStorei(name, name == GL_UNPACK_ALIGNMENT || name == GL_PACK_ALIGNMENT);
	}
	glGetIntegerv(GL_PIXEL_UNPACK_BUFFER_BINDING, &now->unpack);
	glGetIntegerv(GL_PIXEL_PACK_BUFFER_BINDING, &now->pack);
	glGetIntegerv(GL_ARRAY_BUFFER_BINDING, &now->buffer);
	glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &now->read_frame);
	glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &now->draw_frame);
	glGetIntegerv(GL_RENDERBUFFER_BINDING, &now->render);
	/* A renderbuffer is filled out of a texture. */
	now->target = type == GL_RENDERBUFFER ? GL_TEXTURE_2D : type;
	if ((now->bound = binding_of(now->target)))
		glGetIntegerv(now->bound, &now->texture);
	now->scissor = glIsEnabled(GL_SCISSOR_TEST);
	now->linear = glIsEnabled(GL_FRAMEBUFFER_SRGB);
	glDisable(GL_SCISSOR_TEST);
	glDisable(GL_FRAMEBUFFER_SRGB);
	gl.bind_buffer(GL_PIXEL_UNPACK_BUFFER, 0);
	gl.bind_buffer(GL_PIXEL_PACK_BUFFER, 0);
}

static void put_back(const state *before)
{
	UINT index;
	for (index = 0; index < ARRAYSIZE(kept_names); ++index)
		glPixelStorei(kept_names[index], before->stores[index]);
	gl.bind_buffer(GL_PIXEL_UNPACK_BUFFER, (GLuint)before->unpack);
	gl.bind_buffer(GL_PIXEL_PACK_BUFFER, (GLuint)before->pack);
	gl.bind_buffer(GL_ARRAY_BUFFER, (GLuint)before->buffer);
	gl.bind_frame(GL_READ_FRAMEBUFFER, (GLuint)before->read_frame);
	gl.bind_frame(GL_DRAW_FRAMEBUFFER, (GLuint)before->draw_frame);
	gl.bind_render(GL_RENDERBUFFER, (GLuint)before->render);
	if (before->bound)
		glBindTexture(before->target, (GLuint)before->texture);
	if (before->scissor)
		glEnable(GL_SCISSOR_TEST);
	if (before->linear)
		glEnable(GL_FRAMEBUFFER_SRGB);
}

static UINT at_level(UINT size, UINT level) { return max(size >> level, 1); }
static UINT slices_at(const object *of, UINT level) { return of->solid ? at_level(of->slices, level) : of->slices; }
static GLenum face_of(const object *of, UINT slice) { return of->type == GL_TEXTURE_CUBE_MAP ? GL_TEXTURE_CUBE_MAP_POSITIVE_X + of->face + slice : of->type; }
static BOOL layered(const object *of) { return of->type == GL_TEXTURE_3D || of->type == GL_TEXTURE_2D_ARRAY; }

/* Whether the kind of texture the program asked for can be this resource. */
static BOOL suits(const object *of)
{
	switch (of->type) {
	case GL_NONE: return TRUE;
	case GL_RENDERBUFFER: case GL_TEXTURE_RECTANGLE: return !of->solid && of->slices == 1 && of->levels == 1;
	case GL_TEXTURE_2D: return !of->solid && of->slices == 1;
	case GL_TEXTURE_2D_ARRAY: return !of->solid;
	case GL_TEXTURE_CUBE_MAP: return !of->solid && of->slices == 6;
	case GL_TEXTURE_3D: return of->solid;
	}
	return FALSE;
}

BOOL gl_make(const object *of)
{
	const pixel_format *const format = of->format;
	state before;
	UINT level, slice;
	if (!suits(of))
		return FALSE;
	while (glGetError() != GL_NO_ERROR)
		;
	keep(&before, of->type);
	if (of->type == GL_NONE) {
		gl.bind_buffer(GL_ARRAY_BUFFER, of->name);
		gl.buffer_data(GL_ARRAY_BUFFER, of->bytes, NULL, GL_DYNAMIC_DRAW);
	} else if (of->type == GL_RENDERBUFFER) {
		gl.bind_render(GL_RENDERBUFFER, of->name);
		gl.render_storage(GL_RENDERBUFFER, format->internal, of->width, of->height);
	} else {
		glBindTexture(of->type, of->name);
		for (level = 0; level < of->levels; ++level) {
			const UINT width = at_level(of->width, level), height = at_level(of->height, level);
			if (layered(of))
				gl.image_solid(of->type, level, format->internal, width, height, slices_at(of, level), 0, format->format, format->type, NULL);
			for (slice = 0; !layered(of) && slice < of->slices; ++slice)
				glTexImage2D(face_of(of, slice), level, format->internal, width, height, 0, format->format, format->type, NULL);
		}
		if (of->type != GL_TEXTURE_RECTANGLE)
			glTexParameteri(of->type, GL_TEXTURE_MAX_LEVEL, of->levels - 1);
	}
	put_back(&before);
	return glGetError() == GL_NO_ERROR;
}

static BOOL measure_picture(object *of, GLint *internal)
{
	const GLenum face = face_of(of, 0);
	GLint size[3] = {0}, border = 0;
	glBindTexture(of->type, of->name);
	glGetTexLevelParameteriv(face, of->first, GL_TEXTURE_WIDTH, &size[0]);
	glGetTexLevelParameteriv(face, of->first, GL_TEXTURE_HEIGHT, &size[1]);
	glGetTexLevelParameteriv(face, of->first, GL_TEXTURE_DEPTH, &size[2]);
	glGetTexLevelParameteriv(face, of->first, GL_TEXTURE_INTERNAL_FORMAT, internal);
	glGetTexLevelParameteriv(face, of->first, GL_TEXTURE_BORDER, &border);
	of->width = (UINT)size[0];
	of->height = (UINT)size[1];
	of->slices = layered(of) ? (UINT)size[2] : 1;
	of->solid = of->type == GL_TEXTURE_3D;
	return size[0] && size[1] && of->slices && !border;
}

BOOL gl_measure(object *of, GLint *internal)
{
	GLint size[2] = {0};
	state before;
	BOOL there;
	while (glGetError() != GL_NO_ERROR)
		;
	of->levels = of->slices = 1;
	keep(&before, of->type);
	if (of->type == GL_NONE) {
		if ((there = gl.is_buffer(of->name))) {
			gl.bind_buffer(GL_ARRAY_BUFFER, of->name);
			gl.ask_buffer(GL_ARRAY_BUFFER, GL_BUFFER_SIZE, size);
			there = (of->bytes = (UINT)size[0]) != 0;
		}
	} else if (of->type == GL_RENDERBUFFER) {
		if ((there = gl.is_render(of->name))) {
			gl.bind_render(GL_RENDERBUFFER, of->name);
			gl.ask_render(GL_RENDERBUFFER, GL_RENDERBUFFER_WIDTH, &size[0]);
			gl.ask_render(GL_RENDERBUFFER, GL_RENDERBUFFER_HEIGHT, &size[1]);
			gl.ask_render(GL_RENDERBUFFER, GL_RENDERBUFFER_INTERNAL_FORMAT, internal);
			of->width = (UINT)size[0];
			of->height = (UINT)size[1];
			there = size[0] && size[1];
		}
	} else
		there = glIsTexture(of->name) && measure_picture(of, internal);
	put_back(&before);
	return glGetError() == GL_NO_ERROR && there;
}

/* How many rows one call can take: all of them where the distance between two is a number of pixels, or else each alone. */
static UINT together(const object *of, const rows *from, GLenum length, UINT height)
{
	const UINT pixels = from->pitch / of->format->bytes;
	const BOOL whole = from->pitch % of->format->bytes == 0 && pixels <= 8192;
	glPixelStorei(length, whole ? pixels : 0);
	return whole ? height : 1;
}

static void upload(const object *of, GLenum target, UINT level, UINT slice, const rows *from)
{
	const UINT width = at_level(of->width, level), height = at_level(of->height, level), step = together(of, from, GL_UNPACK_ROW_LENGTH, height);
	UINT y;
	for (y = 0; y < height; y += step) {
		const BYTE *const bits = from->bits + (SIZE_T)y * from->pitch;
		if (layered(of))
			gl.part_solid(target, of->first + level, 0, y, slice, width, step, 1, of->format->format, of->format->type, bits);
		else
			glTexSubImage2D(target, of->first + level, 0, y, width, step, of->format->format, of->format->type, bits);
	}
}

/* A renderbuffer takes its pixels only by drawing: a texture of this moment is copied to it. */
static BOOL fill_render(const object *of, const rows *from)
{
	GLuint frames[2], texture;
	BOOL done;
	glGenTextures(1, &texture);
	gl.make_frames(2, frames);
	glBindTexture(GL_TEXTURE_2D, texture);
	glTexImage2D(GL_TEXTURE_2D, 0, of->format->internal, of->width, of->height, 0, of->format->format, of->format->type, NULL);
	glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 0);
	upload(of, GL_TEXTURE_2D, 0, 0, from);
	gl.bind_frame(GL_READ_FRAMEBUFFER, frames[0]);
	gl.frame_flat(GL_READ_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, texture, 0);
	gl.bind_frame(GL_DRAW_FRAMEBUFFER, frames[1]);
	gl.frame_render(GL_DRAW_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, of->name);
	done = gl.frame_status(GL_READ_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE && gl.frame_status(GL_DRAW_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
	if (done)
		gl.blit(0, 0, of->width, of->height, 0, 0, of->width, of->height, GL_COLOR_BUFFER_BIT, GL_NEAREST);
	gl.delete_frames(2, frames);
	glDeleteTextures(1, &texture);
	return done;
}

BOOL gl_take(object *of)
{
	const direct *const calls = of->owner->calls;
	state before;
	rows from;
	UINT level, slice;
	BOOL done = TRUE;
	keep(&before, of->type);
	if (of->type == GL_NONE)
		gl.bind_buffer(GL_ARRAY_BUFFER, of->name);
	else if (of->type != GL_RENDERBUFFER)
		glBindTexture(of->type, of->name);
	for (level = 0; done && level < of->levels; ++level)
		for (slice = 0; done && slice < slices_at(of, level); ++slice) {
			if (!(done = calls->map(of, level, slice, FALSE, &from)))
				break;
			if (of->type == GL_NONE)
				gl.buffer_part(GL_ARRAY_BUFFER, 0, of->bytes, from.bits);
			else if (of->type == GL_RENDERBUFFER)
				done = fill_render(of, &from);
			else
				upload(of, face_of(of, slice), level, slice, &from);
			calls->unmap(of, level, slice);
		}
	put_back(&before);
	return done;
}

static BOOL download(const object *of, UINT level, UINT slice, const rows *to)
{
	const UINT width = at_level(of->width, level), height = at_level(of->height, level);
	UINT y, step;
	if (of->type == GL_RENDERBUFFER)
		gl.frame_render(GL_READ_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, of->name);
	else if (layered(of))
		gl.frame_layer(GL_READ_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, of->name, of->first + level, slice);
	else
		gl.frame_flat(GL_READ_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, face_of(of, slice), of->name, of->first + level);
	if (gl.frame_status(GL_READ_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE)
		return FALSE;
	step = together(of, to, GL_PACK_ROW_LENGTH, height);
	for (y = 0; y < height; y += step)
		glReadPixels(0, y, width, step, of->format->format, of->format->type, to->bits + (SIZE_T)y * to->pitch);
	return TRUE;
}

BOOL gl_give(object *of)
{
	const direct *const calls = of->owner->calls;
	state before;
	rows to;
	GLuint frame = 0;
	UINT level, slice;
	BOOL done = TRUE;
	keep(&before, of->type);
	if (of->type == GL_NONE)
		gl.bind_buffer(GL_ARRAY_BUFFER, of->name);
	else {
		gl.make_frames(1, &frame);
		gl.bind_frame(GL_READ_FRAMEBUFFER, frame);
	}
	for (level = 0; done && level < of->levels; ++level)
		for (slice = 0; done && slice < slices_at(of, level); ++slice) {
			if (!(done = calls->map(of, level, slice, TRUE, &to)))
				break;
			if (of->type == GL_NONE)
				gl.read_buffer(GL_ARRAY_BUFFER, 0, of->bytes, to.bits);
			else
				done = download(of, level, slice, &to);
			calls->unmap(of, level, slice);
		}
	put_back(&before);
	if (frame)
		gl.delete_frames(1, &frame);
	return done;
}
