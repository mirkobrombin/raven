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

void run_callback(GLenum which, std::initializer_list<uint64_t> arguments)
{
	if (!running) return;
	const auto found = running->object->callbacks.find(which);
	if (found != running->object->callbacks.end()) run_guest(found->second, arguments);
}

uint64_t word(const void *value)
{
	return reinterpret_cast<uintptr_t>(value);
}

// A tessellator's function in the form the program registered; the form with the program's value comes first.
void run_tessellator(GLenum which, uint64_t value, void *data)
{
	const bool own = running && running->object->callbacks.contains(which + with_data);
	if (own) run_callback(which + with_data, {value, word(data)});
	else run_callback(which, {value});
}

void tessellator_begin(GLenum type, void *data) { run_tessellator(GLU_TESS_BEGIN, type, data); }
void tessellator_vertex(void *vertex, void *data) { run_tessellator(GLU_TESS_VERTEX, word(vertex), data); }
void tessellator_error(GLenum error, void *data) { run_tessellator(GLU_TESS_ERROR, error, data); }
void tessellator_edge(GLboolean edge, void *data) { run_tessellator(GLU_TESS_EDGE_FLAG, edge, data); }

void tessellator_end(void *data)
{
	const bool own = running && running->object->callbacks.contains(GLU_TESS_END_DATA);
	if (own) run_callback(GLU_TESS_END_DATA, {word(data)});
	else run_callback(GLU_TESS_END, {});
}

// Asks the program for the vertex where edges cross: its place, the four vertices around it and how much each weighs.
void tessellator_combine(GLdouble place[3], void *vertices[4], GLfloat weights[4], void **made, void *data)
{
	*made = nullptr;
	if (!running || running->failure) return;
	try {
		auto &process = *running->process;
		auto &object = *running->object;
		const size_t width = process.mode() == NativeMode::x86 ? 4 : 8;
		constexpr size_t vertices_at = 24, weights_at = 64, made_at = 80, room = 96;
		if (!object.scratch) object.scratch = process.map_memory(4096, PROT_READ | PROT_WRITE);
		std::array<uint8_t, room> bytes{};
		std::memcpy(bytes.data(), place, vertices_at);
		for (size_t index = 0; index < 4; ++index) std::memcpy(bytes.data() + vertices_at + index * width, &vertices[index], width);
		std::memcpy(bytes.data() + weights_at, weights, 4 * sizeof(GLfloat));
		process.write_memory(object.scratch, bytes);
		const uint64_t at = object.scratch;
		if (object.callbacks.contains(GLU_TESS_COMBINE_DATA))
			run_callback(GLU_TESS_COMBINE_DATA, {at, at + vertices_at, at + weights_at, at + made_at, word(data)});
		else
			run_callback(GLU_TESS_COMBINE, {at, at + vertices_at, at + weights_at, at + made_at});
		if (running->failure) return;
		const auto answer = process.read_memory(at + made_at, width);
		std::memcpy(made, answer.data(), width);
	} catch (...) {
		running->failure = std::current_exception();
	}
}

void object_error(GLenum error) { run_callback(GLU_ERROR, {error}); }

_GLUfuncptr tessellator_function(GLenum which)
{
	switch (which) {
	case GLU_TESS_BEGIN: return reinterpret_cast<_GLUfuncptr>(tessellator_begin);
	case GLU_TESS_VERTEX: return reinterpret_cast<_GLUfuncptr>(tessellator_vertex);
	case GLU_TESS_END: return reinterpret_cast<_GLUfuncptr>(tessellator_end);
	case GLU_TESS_ERROR: return reinterpret_cast<_GLUfuncptr>(tessellator_error);
	case GLU_TESS_EDGE_FLAG: return reinterpret_cast<_GLUfuncptr>(tessellator_edge);
	case GLU_TESS_COMBINE: return reinterpret_cast<_GLUfuncptr>(tessellator_combine);
	}
	return nullptr;
}

// How many numbers each point of a curve or a surface has.
size_t point_values(GLenum type)
{
	switch (type) {
	case GL_MAP1_INDEX: case GL_MAP2_INDEX: case GL_MAP1_TEXTURE_COORD_1: case GL_MAP2_TEXTURE_COORD_1: return 1;
	case GL_MAP1_TEXTURE_COORD_2: case GL_MAP2_TEXTURE_COORD_2: case GLU_MAP1_TRIM_2: return 2;
	case GL_MAP1_VERTEX_3: case GL_MAP2_VERTEX_3: case GL_MAP1_NORMAL: case GL_MAP2_NORMAL: case GL_MAP1_TEXTURE_COORD_3:
	case GL_MAP2_TEXTURE_COORD_3: case GLU_MAP1_TRIM_3: return 3;
	case GL_MAP1_VERTEX_4: case GL_MAP2_VERTEX_4: case GL_MAP1_COLOR_4: case GL_MAP2_COLOR_4: case GL_MAP1_TEXTURE_COORD_4:
	case GL_MAP2_TEXTURE_COORD_4: return 4;
	}
	return 0;
}

constexpr GLint most_knots = 1 << 20;

// The numbers of the guest's the library reads, or none where it refuses the call before reading; it is passed room in any case.
std::vector<GLfloat> numbers(ApiCall &call, uint64_t address, size_t count)
{
	auto values = input<GLfloat>(call, address, count);
	values.resize(std::max<size_t>(values.size(), 16));
	return values;
}

}

GluBridge::GluBridge(NativeProcess &process) : state(std::make_unique<State>(process)) {}
GluBridge::~GluBridge() = default;
void GluBridge::set_call(GuestInvoke invoke) { state->invoke = std::move(invoke); }

void GluBridge::register_api(const CallPlacer &place)
{
	auto &s = *state;
	// Runs a call of the library on an object, during which it may call the guest.
	const auto on = [&s](ApiCall &call, Kind kind, auto function) {
		const auto object = s.find(call[0], kind);
		// Windows reads through whatever the program passes; a value that names no object is an address it cannot read.
		if (!object) throw ApiFault{};
		Running scope{&s.process, &s.invoke, object.get()};
		{
			struct Outer {
				Running *previous;
				~Outer() { running = previous; }
			} outer{std::exchange(running, &scope)};
			function(*object);
		}
		if (scope.failure) std::rethrow_exception(scope.failure);
	};
	// A call whose arguments after the object are all values.
	const auto plain = [&place, on]<typename Host, typename... Args>(const char *name, Kind kind, bool draws, void (*function)(Host *, Args...)) {
		place(signature(name, function), draws, [on, kind, function](ApiCall &call) {
			on(call, kind, [&](Object &object) {
				std::array<uint64_t, 4> floating{};
				if constexpr ((std::is_floating_point_v<Args> || ...)) floating = float_arguments(call);
				[&]<size_t... Index>(std::index_sequence<Index...>) {
					function(static_cast<Host *>(object.host), scalar_argument<Args>(call, floating, Index + 1)...);
				}(std::index_sequence_for<Args...>{});
			});
		});
	};
	const auto make = [&place, &s]<typename Host>(const char *name, Kind kind, Host *(*function)()) {
		place(signature(name, function), false, [&s, kind, function](ApiCall &call) { call.ret(s.add(kind, function())); });
	};
	const auto remove = [&place, &s](const char *name, Kind kind) {
		place(Signature{name, 1}, false, [&s, kind](ApiCall &call) {
			const auto object = s.find(call[0], kind);
			if (!object) return;
			if (object->scratch) s.process.unmap_memory(object->scratch);
			s.objects.erase(call[0]);
		});
	};

	make("gluNewQuadric", Kind::quadric, gluNewQuadric);
	remove("gluDeleteQuadric", Kind::quadric);
	plain("gluQuadricDrawStyle", Kind::quadric, false, gluQuadricDrawStyle);
	plain("gluQuadricNormals", Kind::quadric, false, gluQuadricNormals);
	plain("gluQuadricOrientation", Kind::quadric, false, gluQuadricOrientation);
	plain("gluQuadricTexture", Kind::quadric, false, gluQuadricTexture);
	plain("gluCylinder", Kind::quadric, true, gluCylinder);
	plain("gluDisk", Kind::quadric, true, gluDisk);
	plain("gluPartialDisk", Kind::quadric, true, gluPartialDisk);
	plain("gluSphere", Kind::quadric, true, gluSphere);
	place(signature("gluQuadricCallback", gluQuadricCallback), false, [on](ApiCall &call) {
		on(call, Kind::quadric, [&](Object &object) {
			if (call.u32(1) == GLU_ERROR) object.callbacks[GLU_ERROR] = call[2];
			gluQuadricCallback(static_cast<GLUquadric *>(object.host), call.u32(1),
				call[2] ? reinterpret_cast<_GLUfuncptr>(object_error) : nullptr);
		});
	});

	make("gluNewTess", Kind::tessellator, gluNewTess);
	remove("gluDeleteTess", Kind::tessellator);
	plain("gluTessBeginContour", Kind::tessellator, false, gluTessBeginContour);
	plain("gluTessEndContour", Kind::tessellator, false, gluTessEndContour);
	plain("gluTessEndPolygon", Kind::tessellator, false, gluTessEndPolygon);
	plain("gluTessNormal", Kind::tessellator, false, gluTessNormal);
	plain("gluTessProperty", Kind::tessellator, false, gluTessProperty);
	plain("gluBeginPolygon", Kind::tessellator, false, gluBeginPolygon);
	plain("gluNextContour", Kind::tessellator, false, gluNextContour);
	plain("gluEndPolygon", Kind::tessellator, false, gluEndPolygon);
	place(signature("gluTessBeginPolygon", gluTessBeginPolygon), false, [on](ApiCall &call) {
		on(call, Kind::tessellator, [&](Object &object) {
			gluTessBeginPolygon(static_cast<GLUtesselator *>(object.host), reinterpret_cast<void *>(call[1]));
		});
	});
	// The library copies the place and keeps the program's value only to hand it back.
	place(signature("gluTessVertex", gluTessVertex), false, [on](ApiCall &call) {
		on(call, Kind::tessellator, [&](Object &object) {
			auto location = input<GLdouble>(call, call[1], 3);
			gluTessVertex(static_cast<GLUtesselator *>(object.host), location.data(), reinterpret_cast<void *>(call[2]));
		});
	});
	place(signature("gluGetTessProperty", gluGetTessProperty), false, [on](ApiCall &call) {
		on(call, Kind::tessellator, [&](Object &object) {
			output<GLdouble>(call, call[2], 1, [&](GLdouble *value) { gluGetTessProperty(static_cast<GLUtesselator *>(object.host), call.u32(1), value); });
		});
	});
	place(signature("gluTessCallback", gluTessCallback), false, [on](ApiCall &call) {
		on(call, Kind::tessellator, [&](Object &object) {
			auto *tessellator = static_cast<GLUtesselator *>(object.host);
			const auto which = call.u32(1);
			if (which < GLU_TESS_BEGIN || which > GLU_TESS_COMBINE_DATA) {
				gluTessCallback(tessellator, which, nullptr);
				return;
			}
			if (call[2]) object.callbacks[which] = call[2];
			else object.callbacks.erase(which);
			const auto base = which >= GLU_TESS_BEGIN_DATA ? which - with_data : which;
			const bool wanted = object.callbacks.contains(base) || object.callbacks.contains(base + with_data);
			gluTessCallback(tessellator, base + with_data, wanted ? tessellator_function(base) : nullptr);
		});
	});

	make("gluNewNurbsRenderer", Kind::nurbs, gluNewNurbsRenderer);
	remove("gluDeleteNurbsRenderer", Kind::nurbs);
	plain("gluBeginCurve", Kind::nurbs, true, gluBeginCurve);
	plain("gluEndCurve", Kind::nurbs, true, gluEndCurve);
	plain("gluBeginSurface", Kind::nurbs, true, gluBeginSurface);
	plain("gluEndSurface", Kind::nurbs, true, gluEndSurface);
	plain("gluBeginTrim", Kind::nurbs, true, gluBeginTrim);
	plain("gluEndTrim", Kind::nurbs, true, gluEndTrim);
	plain("gluNurbsProperty", Kind::nurbs, false, gluNurbsProperty);
	place(signature("gluGetNurbsProperty", gluGetNurbsProperty), false, [on](ApiCall &call) {
		on(call, Kind::nurbs, [&](Object &object) {
			output<GLfloat>(call, call[2], 1, [&](GLfloat *value) { gluGetNurbsProperty(static_cast<GLUnurbs *>(object.host), call.u32(1), value); });
		});
	});
	place(signature("gluLoadSamplingMatrices", gluLoadSamplingMatrices), false, [on](ApiCall &call) {
		on(call, Kind::nurbs, [&](Object &object) {
			gluLoadSamplingMatrices(static_cast<GLUnurbs *>(object.host), input<GLfloat>(call, call[1], 16).data(),
				input<GLfloat>(call, call[2], 16).data(), input<GLint>(call, call[3], 4).data());
		});
	});
	// Errors are the one thing the version of Windows calls a program for.
	place(signature("gluNurbsCallback", gluNurbsCallback), false, [on](ApiCall &call) {
		on(call, Kind::nurbs, [&](Object &object) {
			auto *nurbs = static_cast<GLUnurbs *>(object.host);
			if (call.u32(1) != GLU_ERROR) {
				gluNurbsCallback(nurbs, 0, nullptr);
				return;
			}
			object.callbacks[GLU_ERROR] = call[2];
			gluNurbsCallback(nurbs, GLU_ERROR, call[2] ? reinterpret_cast<_GLUfuncptr>(object_error) : nullptr);
		});
	});
	// gluNurbsCurve(renderer, knots, the knots, values between points, points, order, kind)
	place(signature("gluNurbsCurve", gluNurbsCurve), true, [on](ApiCall &call) {
		on(call, Kind::nurbs, [&](Object &object) {
			const GLint count = call.i32(1), stride = call.i32(3), order = call.i32(5);
			const size_t values = point_values(call.u32(6));
			const bool read = values && count > 0 && count <= most_knots && order > 0 && count > order && stride >= 0 && stride <= 65536;
			auto knots = numbers(call, call[2], read ? size_t(count) : 0);
			auto points = numbers(call, call[4], read ? size_t(count - order - 1) * size_t(stride) + values : 0);
			gluNurbsCurve(static_cast<GLUnurbs *>(object.host), read ? count : 0, knots.data(), stride, points.data(), order, call.u32(6));
		});
	});
	// gluNurbsSurface(renderer, knots along s, those, knots along t, those, values between points along s and t, points, orders, kind)
	place(signature("gluNurbsSurface", gluNurbsSurface), true, [on](ApiCall &call) {
		on(call, Kind::nurbs, [&](Object &object) {
			const GLint first = call.i32(1), second = call.i32(3), first_stride = call.i32(5), second_stride = call.i32(6);
			const GLint first_order = call.i32(8), second_order = call.i32(9);
			const size_t values = point_values(call.u32(10));
			const auto fits = [](GLint count, GLint order, GLint stride) {
				return count > 0 && count <= most_knots && order > 0 && count > order && stride >= 0 && stride <= 65536;
			};
			const bool read = values && fits(first, first_order, first_stride) && fits(second, second_order, second_stride);
			auto first_knots = numbers(call, call[2], read ? size_t(first) : 0), second_knots = numbers(call, call[4], read ? size_t(second) : 0);
			const size_t span = read ? size_t(first - first_order - 1) * size_t(first_stride) + size_t(second - second_order - 1) * size_t(second_stride) + values : 0;
			auto points = numbers(call, call[7], span);
			gluNurbsSurface(static_cast<GLUnurbs *>(object.host), read ? first : 0, first_knots.data(), read ? second : 0, second_knots.data(),
				first_stride, second_stride, points.data(), first_order, second_order, call.u32(10));
		});
	});
	place(signature("gluPwlCurve", gluPwlCurve), true, [on](ApiCall &call) {
		on(call, Kind::nurbs, [&](Object &object) {
			const GLint count = call.i32(1), stride = call.i32(3);
			const size_t values = point_values(call.u32(4));
			const bool read = values && count > 0 && count <= most_knots && stride >= 0 && stride <= 65536;
			auto points = numbers(call, call[2], read ? size_t(count - 1) * size_t(stride) + values : 0);
			gluPwlCurve(static_cast<GLUnurbs *>(object.host), read ? count : 0, points.data(), stride, call.u32(4));
		});
	});
}

}
