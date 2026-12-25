#include "kernel_context.h"
#include "locale_arguments.h"
#include "locale_format.h"
#include "text.h"

#include <algorithm>
#include <cstring>
#include <ctime>

// The locales as programs ask for them: their names and numbers, what each says of its language and region, dates and times written its
// way, the languages of the interface and the regions of the world.

namespace raven {

namespace {

constexpr uint32_t return_number = 0x20000000, return_genitive = 0x10000000, allow_neutral = 0x08000000;
constexpr uint32_t error_invalid_flags = 1004, error_insufficient_buffer = 122, error_invalid_parameter = 87;

// Writes a text with its terminator and answers its length with it; without a capacity only the length.
void answer_text(ApiCall &call, std::u16string_view text, uint64_t buffer, int32_t capacity)
{
	const size_t needed = text.size() + 1;
	if (capacity < 0 || (capacity && !buffer)) {
		call.fail(error_invalid_parameter);
		return;
	}
	if (capacity && size_t(capacity) < needed) {
		call.fail(error_insufficient_buffer);
		return;
	}
	if (capacity)
		call.put_wide(buffer, std::u16string(text), size_t(capacity));
	call.ret(needed);
}

// The locale with a region a language alone stands for.
Locale with_region(const Locale &locale)
{
	return locale.neutral ? find_locale(region_of(locale)).value_or(locale) : locale;
}

// The kinds that are numbers, which LOCALE_RETURN_NUMBER gives as such.
bool is_number(uint32_t kind)
{
	static constexpr uint32_t kinds[] = {0x1, 0x5, 0x9, 0xa, 0xb, 0xd, 0x11, 0x12, 0x19, 0x1a, 0x1b, 0x1c, 0x21, 0x22, 0x23, 0x24, 0x25, 0x26, 0x27, 0x52, 0x53, 0x54,
		0x55, 0x56, 0x57, 0x5b, 0x70, 0x71, 0x74, 0x75, 0x1004, 0x1005, 0x1009, 0x100a, 0x100b, 0x100c, 0x100d, 0x1010, 0x1011, 0x1012, 0x1014};
	return std::find(std::begin(kinds), std::end(kinds), kind) != std::end(kinds);
}

uint32_t number_of(const std::u16string &text, uint32_t kind)
{
	if (kind != 0x1 && kind != 0x9)
		return locale_number(text);
	uint32_t value = 0;
	for (const auto digit : text)
		value = value * 16 + (digit <= u'9' ? digit - u'0' : digit - u'a' + 10);
	return value;
}

constexpr uint32_t font_signature = 0x58;

void locale_info(KernelContext &context, ApiCall &call, const std::optional<Locale> &locale, bool wide)
{
	const uint32_t flags = call.u32(1), kind = flags & 0xffff;
	const uint64_t buffer = call[2];
	const int32_t capacity = call.i32(3);
	const auto known = locale ? locale_text(*locale, kind, flags & return_genitive) : std::nullopt;
	if (!known || capacity < 0 || (capacity && !buffer)) {
		call.fail(error_invalid_parameter);
		return;
	}
	const auto text = flags & return_genitive ? *known : locale_answer(context, *locale, kind, flags);
	if (flags & return_number) {
		if (!is_number(kind)) {
			call.fail(error_invalid_flags);
			return;
		}
		// The capacity counts characters: two wide ones hold the number.
		const int32_t needed = wide ? 2 : 4;
		if (capacity && capacity < needed) {
			call.fail(error_insufficient_buffer);
			return;
		}
		if (capacity)
			call.store<uint32_t>(buffer, number_of(text, kind));
		call.ret(uint32_t(needed));
		return;
	}
	if (kind == font_signature) {
		// A structure rather than a text: it has no terminator.
		const size_t units = wide ? text.size() : text.size() * 2;
		if (capacity && size_t(capacity) < units) {
			call.fail(error_insufficient_buffer);
			return;
		}
		if (capacity)
			call.write(buffer, std::span<const uint8_t>(reinterpret_cast<const uint8_t *>(text.data()), text.size() * 2));
		call.ret(units);
		return;
	}
	if (wide) {
		answer_text(call, text, buffer, capacity);
		return;
	}
	const auto narrow = to_ansi(text, narrow_page(*locale, flags));
	if (capacity && size_t(capacity) <= narrow.size()) {
		call.fail(error_insufficient_buffer);
		return;
	}
	if (capacity)
		call.put_narrow(buffer, narrow, size_t(capacity));
	call.ret(narrow.size() + 1);
}
