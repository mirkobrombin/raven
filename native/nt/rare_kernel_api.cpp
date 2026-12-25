#include "kernel_context.h"
#include "locales.h"
#include "text.h"

#include <algorithm>
#include <array>
#include <cstring>
#include <cwctype>
#include <optional>

// Calls of kernel32 few programs make: other names and older or longer forms of the usual ones, and settings that have one answer here.

namespace raven {

namespace {

constexpr uint32_t error_access_denied = 5, error_no_more_files = 18, error_not_supported = 50, error_invalid_parameter = 87, error_call_not_implemented = 120,
	error_insufficient_buffer = 122, error_no_more_items = 259, error_cancelled = 1223, error_privilege_not_held = 1314;

struct Rare {
	ApiRegistry &registry;

	uint64_t ask(ApiCall &call, const char *name, std::vector<uint64_t> words) const
	{
		auto inner = call.with(std::move(words));
		registry.handler(name)(inner);
		return inner.result;
	}
	// Another name for a call, with the same words or the first of them.
	void alias(const char *name, uint32_t words, const char *target, size_t kept) const
	{
		registry.add(name, words, [self = *this, target, kept](ApiCall &call) {
			std::vector<uint64_t> first;
			for (size_t index = 0; index < kept; ++index)
				first.push_back(call[index]);
			call.ret(self.ask(call, target, std::move(first)));
		});
	}
	void answer(const char *name, uint32_t words, uint64_t value) const
	{
		registry.add(name, words, [value](ApiCall &call) { call.ret(value); });
	}
	void refuse(const char *name, uint32_t words, uint32_t error) const
	{
		registry.add(name, words, [error](ApiCall &call) { call.fail(error); });
	}
};

// A number of 64 bits, which a 32-bit program passes as two words.
uint64_t long_word(ApiCall &call, size_t at) { return call.pointer_width() == 4 ? call.u32(at) | uint64_t(call.u32(at + 1)) << 32 : call[at]; }
