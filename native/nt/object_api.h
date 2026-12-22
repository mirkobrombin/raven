#pragma once

#include "environment.h"
#include "api.h"
#include "objects.h"

namespace raven {

class NativeObjectAPI {
public:
	NativeObjectAPI(NativeProcess &process, NativeEnvironment &environment, NativeObjects &objects,
		std::chrono::steady_clock::time_point deadline);
	bool dispatch(std::string_view name);
	// Waits belong to the thread scheduler once guest threads exist; only the NT variants stay here.
	void set_cooperative(bool value) { cooperative = value; }
	// With the scheduler, an NT wait that cannot be satisfied lets the other guest threads run until it can be, or its time is up.
	void set_threads(class NativeThreads *value) { threads = value; }
	static std::span<const std::string_view> nt_exports();
	// Closing a handle and comparing two, which other calls answer through as well.
	static void register_handles(ApiRegistry &registry, NativeObjects &objects);
	// The calls a served stub answers without stopping the guest: those above and setting or resetting an event.
	// Setting an event that a thread may wait for is not answered without stopping: it runs again stopped, where the thread it wakes can
	// run first.
	static void register_served(ApiRegistry &registry, NativeObjects &objects, class NativeThreads &threads);
	// NtQueryEvent beside the turn, from the four argument words and the stack pointer. Nothing for a call that reports an error: the
	// usual way answers that one.
	static std::optional<uint64_t> query_alone(NativeProcess &process, const NativeObjects &objects, const uint64_t *arguments);

	void set_deadline(std::chrono::steady_clock::time_point end) { deadline = end; }

private:
	NativeProcess &process;
	NativeEnvironment &environment;
	NativeObjects &objects;
	std::chrono::steady_clock::time_point deadline;
	bool cooperative = false;
	class NativeThreads *threads = nullptr;
	bool file_io(std::string_view name);
};

}
