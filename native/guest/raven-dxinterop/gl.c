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
} gl;

BOOL gl_ready(void)
{
	static const char *const names[] = {"glBindBuffer", "glBufferData", "glBufferSubData", "glGetBufferSubData", "glTexImage3D", "glTexSubImage3D",
		"glGenFramebuffers", "glDeleteFramebuffers", "glBindFramebuffer", "glCheckFramebufferStatus", "glFramebufferTexture2D",
		"glFramebufferTextureLayer", "glFramebufferRenderbuffer", "glBlitFramebuffer", "glBindRenderbuffer", "glRenderbufferStorage"};
	PROC *const calls = (PROC *)&gl;
	UINT index;
	C_ASSERT(sizeof gl == sizeof names);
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
