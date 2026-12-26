// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mirko Brombin
// See LICENSES/MIT.txt.

#define GL_GLEXT_PROTOTYPES
#include "opengl_mappings.h"
#include "shared_gpu_memory.h"
#include "cpu/native_cpu.h"

#include <EGL/egl.h>
#include <algorithm>
#include <cstring>
#include <stdexcept>
#include <string>
#include <sys/mman.h>
#include <unistd.h>

namespace raven {

namespace {

constexpr uint64_t most_mapped = 256ULL << 20, most_copied = 1ULL << 30;

// The driver's call for a buffer by its target or by its name.
void *host_map(BufferMappings::Named buffer, uint64_t offset, uint64_t length, GLbitfield access)
{
	return buffer.target ? glMapBufferRange(buffer.target, GLintptr(offset), GLsizeiptr(length), access) :
		RAVEN_GL_HOST(glMapNamedBufferRange)(buffer.buffer, GLintptr(offset), GLsizeiptr(length), access);
}

GLboolean host_unmap(BufferMappings::Named buffer)
{
	return buffer.target ? glUnmapBuffer(buffer.target) : RAVEN_GL_HOST(glUnmapNamedBuffer)(buffer.buffer);
}

void host_write(BufferMappings::Named buffer, uint64_t offset, std::span<const uint8_t> bytes)
{
	if (buffer.target) glBufferSubData(buffer.target, GLintptr(offset), GLsizeiptr(bytes.size()), bytes.data());
	else RAVEN_GL_HOST(glNamedBufferSubData)(buffer.buffer, GLintptr(offset), GLsizeiptr(bytes.size()), bytes.data());
}

std::vector<uint8_t> host_read(BufferMappings::Named buffer, uint64_t offset, uint64_t length)
{
	std::vector<uint8_t> bytes(length);
	if (buffer.target) glGetBufferSubData(buffer.target, GLintptr(offset), GLsizeiptr(length), bytes.data());
	else RAVEN_GL_HOST(glGetNamedBufferSubData)(buffer.buffer, GLintptr(offset), GLsizeiptr(length), bytes.data());
	return bytes;
}

// Copies the bytes of source that differ from what both sides last agreed on, so that neither side's writes undo the other's.
void copy_changes(const uint8_t *source, uint8_t *snapshot, uint8_t *destination, size_t size)
{
	constexpr size_t block = 256;
	for (size_t start = 0; start < size; start += block) {
		const size_t end = std::min(start + block, size);
		if (!std::memcmp(source + start, snapshot + start, end - start)) continue;
		for (size_t index = start; index < end; ++index)
			if (source[index] != snapshot[index]) destination[index] = snapshot[index] = source[index];
	}
}

}

void (*host_function(const char *name))()
{
	const auto function = eglGetProcAddress(name);
	if (!function) throw std::runtime_error(std::string("the host's OpenGL has no ") + name);
	return reinterpret_cast<void (*)()>(function);
}

struct BufferMappings::Mapping {
	Range range;
	// What to unmap in the program.
	uint64_t base = 0;
	// A lasting mapping's driver memory, and the memory shared with the program that holds its copy.
	uint8_t *host = nullptr, *view = nullptr;
	size_t view_size = 0;
	std::vector<uint8_t> snapshot;
	std::unique_ptr<KeptDescriptors> kept;
};

BufferMappings::BufferMappings(NativeProcess &process) : process(process) {}

BufferMappings::~BufferMappings()
{
	for (auto &[key, mapping] : mappings)
		if (mapping->view) munmap(mapping->view, mapping->view_size);
}

void BufferMappings::release(Mapping &mapping)
{
	if (mapping.view) {
		munmap(mapping.view, mapping.view_size);
		--copies;
	}
	process.unmap_memory(mapping.base);
}
