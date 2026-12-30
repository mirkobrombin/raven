// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mirko Brombin
// See LICENSES/MIT.txt.

#pragma once

#include "opengl_arguments.h"

#include <GL/gl.h>
#include <GL/glext.h>

// What a call's pixels take in the program's memory, or in the buffer bound in its place.
namespace raven {

// The bytes a pixel of format and type takes, or zero for bitmaps, whose pixels are bits.
size_t pixel_bytes(GLenum format, GLenum type);
// The bytes an image of the given size spans in client memory under the pack or unpack state, from its first byte to its last.
size_t pixel_size(GLsizei width, GLsizei height, GLsizei depth, GLenum format, GLenum type, bool pack);
size_t unpack_size(GLsizei width, GLsizei height, GLsizei depth, GLenum format, GLenum type);
// The query of the buffer bound to a target, 0 for a target Raven doesn't know, and the buffer such a query tells.
GLenum buffer_binding(GLenum target);
GLuint bound_buffer(GLenum binding);
// The pixels an upload reads: guest memory, or an offset into the bound unpack buffer, which must lie inside it. A null pointer is
// accepted only where the call allocates without reading.
const void *unpack_data(ApiCall &call, uint64_t address, size_t size, std::vector<uint8_t> &bytes, bool null_allowed = false);

// What the program drew last in its window, before it swaps: BGRA rows from the top down, opaque as Windows shows them. The state of
// the current context stays as it is.
void read_window(uint8_t *rows, uint32_t width, uint32_t height);

// Pixels a read-back writes: into guest memory, or at an offset into the bound pack buffer, which must lie inside it.
template<typename Read> void pack_output(ApiCall &call, uint64_t address, size_t size, Read read)
{
	if (bound_buffer(GL_PIXEL_PACK_BUFFER_BINDING)) {
		GLint64 capacity = 0;
		glGetBufferParameteri64v(GL_PIXEL_PACK_BUFFER, GL_BUFFER_SIZE, &capacity);
		if (capacity < 0 || address > uint64_t(capacity) || size > uint64_t(capacity) - address)
			throw std::runtime_error("OpenGL read-back offset exceeds its buffer");
		read(reinterpret_cast<void *>(address));
		return;
	}
	if (size > (256ULL << 20)) throw std::runtime_error("OpenGL read-back exceeds bounds");
	output<uint8_t>(call, address, size, [&](uint8_t *bytes) { read(bytes); });
}

}
