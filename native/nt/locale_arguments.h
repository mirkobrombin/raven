#pragma once

#include "api.h"
#include "locales.h"

#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace raven {

struct KernelContext;

inline constexpr uint32_t locale_no_user_override = 0x80000000, locale_use_system_page = 0x40000000;

// The locale an argument names by number or by name, a null name standing for the user's; nothing for one Windows does not have.
std::optional<Locale> locale_argument(ApiCall &call, size_t index, bool by_name);
// What a locale says, with the user's changes unless the flags leave them out.
std::u16string locale_answer(KernelContext &context, const Locale &locale, uint32_t kind, uint32_t flags);
// The code page of the narrow form of a locale function: the locale's own unless the flags ask for the system's.
uint32_t narrow_page(const Locale &locale, uint32_t flags);

// A text an enumeration hands to the program's routine and the arguments that follow it.
struct EnumeratedText {
	std::u16string text;
	std::vector<uint64_t> extra;
};
// Hands each text to the routine until it answers FALSE; the call then succeeds.
void enumerate_texts(KernelContext &context, ApiCall &call, uint64_t routine, const std::vector<EnumeratedText> &texts, bool wide, uint32_t page);

}
