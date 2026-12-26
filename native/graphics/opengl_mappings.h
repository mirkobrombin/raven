// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mirko Brombin
// See LICENSES/MIT.txt.

#pragma once

#include <GL/gl.h>
#include <GL/glext.h>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <utility>
#include <vector>

namespace raven {

class NativeProcess;

// The buffer ranges a program has mapped. Guest memory stands in for the driver's mapping: filled from the buffer when the program reads
// it, and written to the buffer when the program unmaps or flushes it. A mapping that lasts while the buffer is used is the driver's own
// memory where the driver's file can be mapped into the program too, and elsewhere a copy brought up to date around the calls that use it.
class BufferMappings {
public:
	explicit BufferMappings(NativeProcess &process);
	~BufferMappings();
	BufferMappings(const BufferMappings &) = delete;
	BufferMappings &operator=(const BufferMappings &) = delete;

	// A buffer as a call names it: the one bound to a target, or one by its own name when target is 0.
	struct Named { GLenum target = 0; GLuint buffer = 0; };
	struct Range { uint64_t address = 0, offset = 0, length = 0; GLbitfield access = 0; };

	uint64_t map(uint64_t context, Named buffer, uint64_t offset, uint64_t length, GLbitfield access);
	GLboolean unmap(uint64_t context, Named buffer);
	void flush(uint64_t context, Named buffer, uint64_t offset, uint64_t length);
	const Range *find(uint64_t context, GLuint buffer) const;
	// Deleting a buffer or its context unmaps it.
	void forget(uint64_t context, std::optional<GLuint> buffer = {});

	// Whether a context has lasting mappings that are copies, and the copies made before the driver reads and after it wrote.
	bool copied(uint64_t context) const { return copies && contains_copy(context); }
	void to_driver(uint64_t context);
	void from_driver(uint64_t context);

private:
	struct Mapping;
	using Key = std::pair<uint64_t, GLuint>;
	bool contains_copy(uint64_t context) const;
	uint64_t map_lasting(Key key, Named buffer, uint64_t offset, uint64_t length, GLbitfield access);
	void release(Mapping &mapping);

	NativeProcess &process;
	std::map<Key, std::unique_ptr<Mapping>> mappings;
	size_t copies = 0;
};

// The host's function of a name, whose type is that of its prototype. Calls newer than the library Raven links are found this way.
void (*host_function(const char *name))();
template<typename Function> Function &host_call(const char *name)
{
	return *reinterpret_cast<Function *>(host_function(name));
}
#define RAVEN_GL_HOST(name) host_call<decltype(name)>(#name)

}
