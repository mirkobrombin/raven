// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mirko Brombin
// See LICENSES/MIT.txt.

#pragma once

#include "opengl_arguments.h"

#include <GL/gl.h>
#include <GL/glext.h>
#include <atomic>
#include <mutex>
#include <string>

namespace raven {

// The messages the driver gives about a context's calls, for the program's own function. The driver may give them while it works, or from
// a thread of its own; the program gets them after the call that was being made.
class OpenGLDebug {
public:
	OpenGLDebug() = default;
	OpenGLDebug(const OpenGLDebug &) = delete;
	OpenGLDebug &operator=(const OpenGLDebug &) = delete;

	// Takes the program's function, or no more when it is 0, for the context that is current.
	void listen(uint64_t function, uint64_t parameter);
	uint64_t listener() const { return function; }
	uint64_t listener_parameter() const { return parameter; }
	bool waiting() const { return any.load(std::memory_order_acquire); }
	void deliver(ApiCall &call, const GuestInvoke &invoke);

private:
	struct Message { GLenum source, type; GLuint id; GLenum severity; std::string text; };
	static void APIENTRY receive(GLenum source, GLenum type, GLuint id, GLenum severity, GLsizei length, const GLchar *text, const void *self);

	uint64_t function = 0, parameter = 0;
	std::mutex lock;
	std::vector<Message> messages;
	std::atomic<bool> any{false};
};

}
