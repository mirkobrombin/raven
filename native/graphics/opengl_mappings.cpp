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

bool BufferMappings::contains_copy(uint64_t context) const
{
	return std::ranges::any_of(mappings, [context](const auto &entry) { return entry.first.first == context && entry.second->view; });
}

const BufferMappings::Range *BufferMappings::find(uint64_t context, GLuint buffer) const
{
	const auto found = mappings.find({context, buffer});
	return found == mappings.end() ? nullptr : &found->second->range;
}

uint64_t BufferMappings::map(uint64_t context, Named buffer, uint64_t offset, uint64_t length, GLbitfield access)
{
	const Key key{context, buffer.buffer};
	GLint64 size = 0;
	if (buffer.buffer) {
		if (buffer.target) glGetBufferParameteri64v(buffer.target, GL_BUFFER_SIZE, &size);
		else RAVEN_GL_HOST(glGetNamedBufferParameteri64v)(buffer.buffer, GL_BUFFER_SIZE, &size);
	}
	const bool lasting = access & GL_MAP_PERSISTENT_BIT;
	const bool valid = buffer.buffer && size >= 0 && length && offset <= uint64_t(size) && length <= uint64_t(size) - offset &&
		(access & (GL_MAP_READ_BIT | GL_MAP_WRITE_BIT)) && !mappings.contains(key) && (lasting || length <= most_mapped);
	if (!valid) {
		// The driver raises the error a refused mapping raises; a mapping it grants anyway is undone at once.
		if (host_map(buffer, offset, length, access)) host_unmap(buffer);
		return 0;
	}
	if (lasting) return map_lasting(key, buffer, offset, length, access);
	auto mapping = std::make_unique<Mapping>();
	mapping->base = process.map_memory(size_t((length + 4095) & ~uint64_t(4095)), PROT_READ | PROT_WRITE);
	mapping->range = {mapping->base, offset, length, access};
	if (!(access & (GL_MAP_INVALIDATE_RANGE_BIT | GL_MAP_INVALIDATE_BUFFER_BIT)))
		process.write_memory(mapping->base, host_read(buffer, offset, length));
	return mappings.emplace(key, std::move(mapping)).first->second->range.address;
}

uint64_t BufferMappings::map_lasting(Key key, Named buffer, uint64_t offset, uint64_t length, GLbitfield access)
{
	auto mapping = std::make_unique<Mapping>();
	void *host = nullptr;
	mapping->kept = std::make_unique<KeptDescriptors>([&] { host = host_map(buffer, offset, length, access); });
	if (!host) return 0;
	mapping->host = static_cast<uint8_t *>(host);
	if (const auto shared = map_gpu_memory(process, host, size_t(length), mapping->kept.get())) {
		mapping->base = shared->base;
		mapping->range = {shared->address, offset, length, access};
	} else {
		if (length > most_copied) {
			host_unmap(buffer);
			throw std::runtime_error("a lasting OpenGL mapping exceeds bounds");
		}
		mapping->view_size = size_t((length + 4095) & ~uint64_t(4095));
		const int file = memfd_create("raven-opengl-mapping", MFD_CLOEXEC);
		void *view = MAP_FAILED;
		if (file >= 0 && ftruncate(file, off_t(mapping->view_size)) == 0)
			view = mmap(nullptr, mapping->view_size, PROT_READ | PROT_WRITE, MAP_SHARED, file, 0);
		if (view == MAP_FAILED) {
			if (file >= 0) close(file);
			host_unmap(buffer);
			throw std::runtime_error("cannot make a copy of an OpenGL mapping");
		}
		mapping->view = static_cast<uint8_t *>(view);
		// Reading the driver's own mapping can be very slow, and asking for the buffer's bytes isn't.
		mapping->snapshot = host_read(buffer, offset, length);
		std::copy(mapping->snapshot.begin(), mapping->snapshot.end(), mapping->view);
		mapping->base = process.map_shared(file, mapping->view_size);
		close(file);
		mapping->range = {mapping->base, offset, length, access};
		++copies;
	}
	return mappings.emplace(key, std::move(mapping)).first->second->range.address;
}

void BufferMappings::to_driver(uint64_t context)
{
	for (auto &[key, mapping] : mappings)
		if (key.first == context && mapping->view && (mapping->range.access & GL_MAP_WRITE_BIT))
			copy_changes(mapping->view, mapping->snapshot.data(), mapping->host, mapping->snapshot.size());
}

void BufferMappings::from_driver(uint64_t context)
{
	for (auto &[key, mapping] : mappings)
		if (key.first == context && mapping->view && (mapping->range.access & GL_MAP_READ_BIT))
			copy_changes(mapping->host, mapping->snapshot.data(), mapping->view, mapping->snapshot.size());
}

void BufferMappings::flush(uint64_t context, Named buffer, uint64_t offset, uint64_t length)
{
	const auto found = mappings.find({context, buffer.buffer});
	Mapping *mapping = found == mappings.end() ? nullptr : found->second.get();
	const bool valid = mapping && (mapping->range.access & GL_MAP_FLUSH_EXPLICIT_BIT) && offset <= mapping->range.length &&
		length <= mapping->range.length - offset;
	if (valid && !mapping->host) {
		host_write(buffer, mapping->range.offset + offset, process.read_memory(mapping->range.address + offset, size_t(length)));
		return;
	}
	if (valid && mapping->view) copy_changes(mapping->view + offset, mapping->snapshot.data() + offset, mapping->host + offset, size_t(length));
	if (buffer.target) glFlushMappedBufferRange(buffer.target, GLintptr(offset), GLsizeiptr(length));
	else RAVEN_GL_HOST(glFlushMappedNamedBufferRange)(buffer.buffer, GLintptr(offset), GLsizeiptr(length));
}

GLboolean BufferMappings::unmap(uint64_t context, Named buffer)
{
	const auto found = mappings.find({context, buffer.buffer});
	if (found == mappings.end()) return host_unmap(buffer);
	const auto mapping = std::move(found->second);
	mappings.erase(found);
	const auto &range = mapping->range;
	GLboolean result = GL_TRUE;
	if (mapping->host) {
		if (mapping->view && (range.access & GL_MAP_WRITE_BIT))
			copy_changes(mapping->view, mapping->snapshot.data(), mapping->host, mapping->snapshot.size());
		result = host_unmap(buffer);
	} else if ((range.access & GL_MAP_WRITE_BIT) && !(range.access & GL_MAP_FLUSH_EXPLICIT_BIT)) {
		host_write(buffer, range.offset, process.read_memory(range.address, size_t(range.length)));
	}
	release(*mapping);
	return result;
}

void BufferMappings::forget(uint64_t context, std::optional<GLuint> buffer)
{
	for (auto entry = mappings.begin(); entry != mappings.end();) {
		if (entry->first.first != context || (buffer && entry->first.second != *buffer)) { ++entry; continue; }
		release(*entry->second);
		entry = mappings.erase(entry);
	}
}

}
