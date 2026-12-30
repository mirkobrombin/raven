// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mirko Brombin
// See LICENSES/MIT.txt.

#define GL_GLEXT_PROTOTYPES
#include "opengl_pixels.h"

#include <cstring>
#include <iterator>
#include <vector>

namespace raven {

size_t pixel_bytes(GLenum format, GLenum type)
{
	switch (type) {
	case GL_BITMAP:
		if (format != GL_COLOR_INDEX && format != GL_STENCIL_INDEX) throw std::runtime_error("unsupported OpenGL bitmap format");
		return 0;
	case GL_UNSIGNED_BYTE_3_3_2: case GL_UNSIGNED_BYTE_2_3_3_REV: return 1;
	case GL_UNSIGNED_SHORT_5_6_5: case GL_UNSIGNED_SHORT_5_6_5_REV: case GL_UNSIGNED_SHORT_4_4_4_4: case GL_UNSIGNED_SHORT_4_4_4_4_REV:
	case GL_UNSIGNED_SHORT_5_5_5_1: case GL_UNSIGNED_SHORT_1_5_5_5_REV: return 2;
	case GL_UNSIGNED_INT_8_8_8_8: case GL_UNSIGNED_INT_8_8_8_8_REV: case GL_UNSIGNED_INT_10_10_10_2: case GL_UNSIGNED_INT_2_10_10_10_REV:
	case GL_UNSIGNED_INT_10F_11F_11F_REV: case GL_UNSIGNED_INT_5_9_9_9_REV: case GL_UNSIGNED_INT_24_8: return 4;
	case GL_FLOAT_32_UNSIGNED_INT_24_8_REV: return 8;
	}
	if (format == GL_DEPTH_STENCIL) throw std::runtime_error("unsupported OpenGL depth-stencil element");
	size_t components = 0, element = 0;
	switch (format) {
	case GL_RED: case GL_GREEN: case GL_BLUE: case GL_ALPHA: case GL_LUMINANCE: case GL_DEPTH_COMPONENT: case GL_STENCIL_INDEX:
	case GL_COLOR_INDEX: case GL_RED_INTEGER: case GL_GREEN_INTEGER: case GL_BLUE_INTEGER: case GL_ALPHA_INTEGER: components = 1; break;
	case GL_RG: case GL_LUMINANCE_ALPHA: case GL_RG_INTEGER: components = 2; break;
	case GL_RGB: case GL_BGR: case GL_RGB_INTEGER: case GL_BGR_INTEGER: components = 3; break;
	case GL_RGBA: case GL_BGRA: case GL_RGBA_INTEGER: case GL_BGRA_INTEGER: components = 4; break;
	default: throw std::runtime_error("unsupported OpenGL texture format");
	}
	switch (type) {
	case GL_UNSIGNED_BYTE: case GL_BYTE: element = 1; break;
	case GL_UNSIGNED_SHORT: case GL_SHORT: case GL_HALF_FLOAT: element = 2; break;
	case GL_UNSIGNED_INT: case GL_INT: case GL_FLOAT: element = 4; break;
	default: throw std::runtime_error("unsupported OpenGL texture element");
	}
	return components * element;
}

size_t pixel_size(GLsizei width, GLsizei height, GLsizei depth, GLenum format, GLenum type, bool pack)
{
	if (width < 0 || height < 0 || depth < 0 || width > 8192 || height > 8192 || depth > 2048)
		throw std::runtime_error("OpenGL texture dimensions exceed bounds");
	if (!width || !height || !depth) return 0;
	const size_t bytes_per_pixel = pixel_bytes(format, type);
	GLint alignment = 0, row = 0, image = 0, skip_rows = 0, skip_pixels = 0, skip_images = 0;
	glGetIntegerv(pack ? GL_PACK_ALIGNMENT : GL_UNPACK_ALIGNMENT, &alignment);
	glGetIntegerv(pack ? GL_PACK_ROW_LENGTH : GL_UNPACK_ROW_LENGTH, &row);
	glGetIntegerv(pack ? GL_PACK_IMAGE_HEIGHT : GL_UNPACK_IMAGE_HEIGHT, &image);
	glGetIntegerv(pack ? GL_PACK_SKIP_ROWS : GL_UNPACK_SKIP_ROWS, &skip_rows);
	glGetIntegerv(pack ? GL_PACK_SKIP_PIXELS : GL_UNPACK_SKIP_PIXELS, &skip_pixels);
	glGetIntegerv(pack ? GL_PACK_SKIP_IMAGES : GL_UNPACK_SKIP_IMAGES, &skip_images);
	if ((alignment != 1 && alignment != 2 && alignment != 4 && alignment != 8) || row < 0 || image < 0 ||
		skip_rows < 0 || skip_pixels < 0 || skip_images < 0 || row > 8192 || image > 8192 ||
		skip_rows > 8192 || skip_pixels > 8192 || skip_images > 2048)
		throw std::runtime_error("OpenGL unpack state exceeds bounds");
	const size_t pixels = size_t(row ? row : width);
	// A bitmap row holds a bit for each pixel; skipped pixels are skipped bits.
	const size_t stride = bytes_per_pixel ? ((pixels * bytes_per_pixel + alignment - 1) / alignment) * alignment :
		(((pixels + 7) / 8 + alignment - 1) / alignment) * alignment;
	const size_t last_row = bytes_per_pixel ? (size_t(skip_pixels) + width) * bytes_per_pixel : (size_t(skip_pixels) + width + 7) / 8;
	const size_t layer = stride * size_t(image ? image : height);
	const size_t bytes = (size_t(skip_images) + depth - 1) * layer + (size_t(skip_rows) + height - 1) * stride + last_row;
	if (bytes > (256ULL << 20)) throw std::runtime_error("OpenGL texture upload exceeds bounds");
	return bytes;
}

size_t unpack_size(GLsizei width, GLsizei height, GLsizei depth, GLenum format, GLenum type)
{
	return pixel_size(width, height, depth, format, type, false);
}

GLenum buffer_binding(GLenum target)
{
	switch (target) {
	case GL_ARRAY_BUFFER: return GL_ARRAY_BUFFER_BINDING;
	case GL_ELEMENT_ARRAY_BUFFER: return GL_ELEMENT_ARRAY_BUFFER_BINDING;
	case GL_PIXEL_PACK_BUFFER: return GL_PIXEL_PACK_BUFFER_BINDING;
	case GL_PIXEL_UNPACK_BUFFER: return GL_PIXEL_UNPACK_BUFFER_BINDING;
	case GL_UNIFORM_BUFFER: return GL_UNIFORM_BUFFER_BINDING;
	case GL_TEXTURE_BUFFER: return GL_TEXTURE_BUFFER_BINDING;
	case GL_TRANSFORM_FEEDBACK_BUFFER: return GL_TRANSFORM_FEEDBACK_BUFFER_BINDING;
	case GL_COPY_READ_BUFFER: return GL_COPY_READ_BUFFER_BINDING;
	case GL_COPY_WRITE_BUFFER: return GL_COPY_WRITE_BUFFER_BINDING;
	case GL_DRAW_INDIRECT_BUFFER: return GL_DRAW_INDIRECT_BUFFER_BINDING;
	case GL_DISPATCH_INDIRECT_BUFFER: return GL_DISPATCH_INDIRECT_BUFFER_BINDING;
	case GL_SHADER_STORAGE_BUFFER: return GL_SHADER_STORAGE_BUFFER_BINDING;
	case GL_ATOMIC_COUNTER_BUFFER: return GL_ATOMIC_COUNTER_BUFFER_BINDING;
	case GL_PARAMETER_BUFFER: return GL_PARAMETER_BUFFER_BINDING;
	case GL_QUERY_BUFFER: return GL_QUERY_BUFFER_BINDING;
	default: return 0;
	}
}

GLuint bound_buffer(GLenum binding)
{
	GLint buffer = 0;
	if (binding) glGetIntegerv(binding, &buffer);
	return GLuint(buffer);
}

const void *unpack_data(ApiCall &call, uint64_t address, size_t size, std::vector<uint8_t> &bytes, bool null_allowed)
{
	if (bound_buffer(GL_PIXEL_UNPACK_BUFFER_BINDING)) {
		GLint64 capacity = 0;
		glGetBufferParameteri64v(GL_PIXEL_UNPACK_BUFFER, GL_BUFFER_SIZE, &capacity);
		if (capacity < 0 || address > uint64_t(capacity) || size > uint64_t(capacity) - address)
			throw std::runtime_error("OpenGL upload offset exceeds its buffer");
		return reinterpret_cast<const void *>(address);
	}
	if (!address && null_allowed) return nullptr;
	bytes = call.read(address, size);
	return bytes.data();
}

void read_window(uint8_t *rows, uint32_t width, uint32_t height)
{
	static constexpr GLenum packing[]{GL_PACK_SWAP_BYTES, GL_PACK_LSB_FIRST, GL_PACK_ROW_LENGTH, GL_PACK_SKIP_ROWS, GL_PACK_SKIP_PIXELS,
		GL_PACK_ALIGNMENT};
	GLint packed[std::size(packing)]{}, buffer = 0;
	GLboolean twofold = GL_FALSE;
	const auto pack_buffer = bound_buffer(GL_PIXEL_PACK_BUFFER_BINDING), frame = bound_buffer(GL_READ_FRAMEBUFFER_BINDING);
	if (frame) glBindFramebuffer(GL_READ_FRAMEBUFFER, 0);
	if (pack_buffer) glBindBuffer(GL_PIXEL_PACK_BUFFER, 0);
	for (size_t index = 0; index < std::size(packing); ++index) {
		glGetIntegerv(packing[index], &packed[index]);
		glPixelStorei(packing[index], packing[index] == GL_PACK_ALIGNMENT ? 4 : 0);
	}
	glGetIntegerv(GL_READ_BUFFER, &buffer);
	glGetBooleanv(GL_DOUBLEBUFFER, &twofold);
	glReadBuffer(twofold ? GL_BACK : GL_FRONT);
	std::vector<uint32_t> pixels(size_t(width) * height);
	glReadPixels(0, 0, GLsizei(width), GLsizei(height), GL_BGRA, GL_UNSIGNED_BYTE, pixels.data());
	glReadBuffer(GLenum(buffer));
	for (size_t index = 0; index < std::size(packing); ++index)
		glPixelStorei(packing[index], packed[index]);
	if (pack_buffer) glBindBuffer(GL_PIXEL_PACK_BUFFER, pack_buffer);
	if (frame) glBindFramebuffer(GL_READ_FRAMEBUFFER, frame);
	for (auto &pixel : pixels)
		pixel |= 0xff000000U;
	const size_t row = size_t(width) * 4;
	for (uint32_t y = 0; y < height; ++y)
		std::memcpy(rows + y * row, pixels.data() + size_t(height - 1 - y) * width, row);
}

}
