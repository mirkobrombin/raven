// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mirko Brombin
// See LICENSES/MIT.txt.

#define GL_GLEXT_PROTOTYPES
#include "opengl_debug.h"
#include "opengl_mappings.h"

#include <algorithm>
#include <cstring>
#include <sys/mman.h>

namespace raven {

void OpenGLDebug::receive(GLenum source, GLenum type, GLuint id, GLenum severity, GLsizei length, const GLchar *text, const void *self)
{
	auto &debug = *static_cast<OpenGLDebug *>(const_cast<void *>(self));
	constexpr size_t most_waiting = 1024;
	const std::lock_guard guard(debug.lock);
	if (debug.messages.size() >= most_waiting) return;
	debug.messages.push_back({source, type, id, severity, std::string(text, length < 0 ? std::strlen(text) : size_t(length))});
	debug.any.store(true, std::memory_order_release);
}

void OpenGLDebug::listen(uint64_t listener, uint64_t listener_parameter)
{
	function = listener;
	parameter = listener_parameter;
	RAVEN_GL_HOST(glDebugMessageCallback)(function ? receive : nullptr, this);
	const std::lock_guard guard(lock);
	messages.clear();
	any.store(false, std::memory_order_release);
}

void OpenGLDebug::deliver(ApiCall &call, const GuestInvoke &invoke)
{
	std::vector<Message> given;
	{
		const std::lock_guard guard(lock);
		given.swap(messages);
		any.store(false, std::memory_order_release);
	}
	if (given.empty() || !function || !invoke) return;
	// The texts are the program's to read while its function runs, which may call OpenGL again and get further messages.
	size_t room = 0;
	for (const auto &message : given) room = std::max(room, message.text.size() + 1);
	struct Texts {
		NativeProcess &process;
		const uint64_t address;
		~Texts() { process.unmap_memory(address); }
	} texts{call.process, call.process.map_memory((room + 4095) & ~size_t(4095), PROT_READ | PROT_WRITE)};
	for (const auto &message : given) {
		if (!function) return;
		call.write(texts.address, {reinterpret_cast<const uint8_t *>(message.text.c_str()), message.text.size() + 1});
		const std::array<uint64_t, 7> arguments{message.source, message.type, message.id, message.severity, message.text.size(), texts.address, parameter};
		if (const auto result = invoke(function, arguments); result.stop != NativeStop::returned) throw result;
	}
}

}
