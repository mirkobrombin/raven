#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <dlfcn.h>

// Finds the function numbered index of a library, loading the library when it isn't yet, and leaves its address in the function's slot.
// The table is the one scripts/generate-first-use.py writes: offsets from its start to the slots, the library's name and each function's.
// Two threads that come at once find the same address.
extern "C" __attribute__((visibility("hidden"))) void *raven_first_use(const int32_t *table, uint32_t index)
{
	const auto *start = reinterpret_cast<const char *>(table);
	const char *library = start + table[1], *name = start + table[2 + index];
	// Its names are for everyone, as those of a library the program is linked with: other libraries look for them among all.
	void *const handle = ::dlopen(library, RTLD_LAZY | RTLD_GLOBAL);
	void *const function = handle ? ::dlsym(handle, name) : nullptr;
	if (!function) {
		std::fprintf(stderr, "raven: cannot use %s of %s, which this program needs: %s\n", name, library, ::dlerror());
		std::abort();
	}
	auto *const slots = reinterpret_cast<void **>(reinterpret_cast<uintptr_t>(start) + uintptr_t(intptr_t(table[0])));
	__atomic_store_n(slots + index, function, __ATOMIC_RELEASE);
	return function;
}
