#include "access_token.h"
#include "kernel_context.h"
#include "protected_data.h"
#include "registry.h"
#include "text.h"

#include <cstring>
#include <memory>

// What advapi32 says of the machine and its services as a whole: the local security policy and the secrets kept there, event tracing, the
// cryptographic providers, the lists of services, and the calls that need rights the user does not have.

namespace raven {

namespace {

constexpr uint32_t error_file_not_found = 2, error_access_denied = 5, error_invalid_handle = 6, error_invalid_parameter = 87,
	error_insufficient_buffer = 122, error_more_data = 234, error_no_more_items = 259, error_no_shutdown_in_progress = 1116, error_logon_failure = 1326,
	error_no_such_privilege = 1313, error_service_does_not_exist = 1060, error_trace_not_found = 4201, error_not_encrypted = 6007;
constexpr uint32_t status_access_denied = 0xc0000022, status_invalid_parameter = 0xc000000d, status_no_memory = 0xc0000017, status_not_found = 0xc0000034,
	status_no_more_entries = 0x8000001a;

uint64_t serve(const ApiRegistry &registry, ApiCall &call, std::string_view name, std::vector<uint64_t> arguments)
{
	auto inner = call.with(std::move(arguments));
	registry.find(name)->second(inner);
	return inner.result;
}

// Text for a caller that tells the characters its buffer holds and learns those the text takes, or needs with its end.
void answer_text(ApiCall &call, uint64_t buffer, uint64_t count, const std::u16string &text, bool wide)
{
	const uint32_t capacity = call.load<uint32_t>(count);
	if (!buffer || capacity <= text.size()) {
		call.store<uint32_t>(count, uint32_t(text.size() + 1));
		call.fail(error_insufficient_buffer);
		return;
	}
	if (wide)
		call.put_wide(buffer, text, capacity);
	else
		call.put_narrow(buffer, to_ansi(text, 1252), capacity);
	call.store<uint32_t>(count, uint32_t(text.size()));
	call.ret(1);
}

// The text of an LSA_UNICODE_STRING.
std::u16string counted_text(ApiCall &call, uint64_t address)
{
	const size_t length = address ? call.load<uint16_t>(address) / 2 : 0;
	std::u16string text(length, 0);
	if (length)
		std::memcpy(text.data(), call.read(call.load_pointer(address + call.pointer_width()), length * 2).data(), length * 2);
	return text;
}

// A block the program frees on its own: an LSA_UNICODE_STRING, what else its structure holds, and the bytes they point at.
class PolicyBlock {
public:
	explicit PolicyBlock(size_t width) : width(width) {}
	void text(const std::u16string &value)
	{
		const auto size = uint16_t(value.size() * 2), room = uint16_t(size + 2);
		std::vector<uint8_t> data(room);
		std::memcpy(data.data(), value.data(), size);
		const size_t at = fixed.size();
		fixed.resize(at + width);
		std::memcpy(fixed.data() + at, &size, 2);
		std::memcpy(fixed.data() + at + 2, &room, 2);
		pointer(std::move(data));
	}
	void pointer(std::vector<uint8_t> data)
	{
		links.emplace_back(fixed.size(), std::move(data));
		fixed.resize(fixed.size() + width);
	}
	void bytes(size_t count) { fixed.resize(fixed.size() + count); }
	uint64_t place(ApiCall &call, GuestAllocator &allocator) const
	{
		auto image = fixed;
		size_t total = fixed.size();
		for (const auto &[at, data] : links)
			total += (data.size() + 7) / 8 * 8;
		const auto block = allocator.allocate(total, true);
		if (!block)
			return 0;
		for (const auto &[at, data] : links) {
			const uint64_t address = data.empty() ? 0 : block + image.size();
			std::memcpy(image.data() + at, &address, width);
			image.insert(image.end(), data.begin(), data.end());
			image.resize((image.size() + 7) / 8 * 8);
		}
		call.write(block, image);
		return block;
	}
