// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Mirko Brombin
// See LICENSES/MIT.txt.

#include "glu_bridge.h"

#include <GL/gl.h>
#include <GL/glu.h>
#include <algorithm>
#include <exception>
#include <map>
#include <sys/mman.h>

namespace raven {

namespace {

enum class Kind { quadric, tessellator, nurbs };

struct Object {
	Object(Kind own_kind, void *made) : kind(own_kind), host(made) {}
	Object(const Object &) = delete;
	~Object()
	{
		switch (kind) {
		case Kind::quadric: gluDeleteQuadric(static_cast<GLUquadric *>(host)); break;
		case Kind::tessellator: gluDeleteTess(static_cast<GLUtesselator *>(host)); break;
		case Kind::nurbs: gluDeleteNurbsRenderer(static_cast<GLUnurbs *>(host)); break;
		}
	}

	const Kind kind;
	void *const host;
	// The guest's functions by what they are called for.
	std::map<GLenum, uint64_t> callbacks{};
	// Guest memory for the arrays a function that joins vertices is passed.
	uint64_t scratch = 0;
};

// The forms of a tessellator's functions that also get the program's own value come this far after the plain ones.
constexpr GLenum with_data = GLU_TESS_BEGIN_DATA - GLU_TESS_BEGIN;

}

struct GluBridge::State {
	explicit State(NativeProcess &owner) : process(owner)
	{
		if (process.mode() == NativeMode::x86) next = 0x48000004;
	}

	uint64_t add(Kind kind, void *host)
	{
		if (!host) return 0;
		const auto token = next;
		next += 4;
		objects.emplace(token, std::make_shared<Object>(kind, host));
		return token;
	}

	// Shared, as a function of the guest's may delete the object a call is using.
	std::shared_ptr<Object> find(uint64_t token, Kind kind) const
	{
		const auto found = objects.find(token);
		return found != objects.end() && found->second->kind == kind ? found->second : nullptr;
	}

	NativeProcess &process;
	GuestInvoke invoke;
	std::map<uint64_t, std::shared_ptr<Object>> objects;
	uint64_t next = 0x4800000000000004ULL;
};

namespace {

// The call of the library a host thread is in, for the functions the library calls back.
struct Running {
	NativeProcess *process;
	const GuestInvoke *invoke;
	Object *object;
	std::exception_ptr failure{};
};

thread_local Running *running = nullptr;

// Runs a function of the guest's. What stops the guest there waits until the library has returned, as its frames cannot be left.
void run_guest(uint64_t function, std::initializer_list<uint64_t> arguments)
{
	if (!running || running->failure || !function) return;
	try {
		const std::vector<uint64_t> words(arguments);
		auto &scope = *running;
		const auto result = (*scope.invoke)(function, words);
		running = &scope;
		if (result.stop != NativeStop::returned) throw result;
	} catch (...) {
		running->failure = std::current_exception();
	}
}
