#include "mailslot.h"

#include "child_process.h"
#include "host_names.h"
#include "kernel_context.h"
#include "pipe.h"
#include "security_attributes.h"
#include "text.h"

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <chrono>
#include <poll.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

namespace raven {

namespace {

constexpr uint32_t error_file_not_found = 2, error_access_denied = 5, error_invalid_handle = 6, error_not_enough_memory = 8, error_handle_eof = 38,
	error_invalid_parameter = 87, error_sem_timeout = 121, error_insufficient_buffer = 122, error_invalid_name = 123, error_already_exists = 183,
	error_aborted = 995, error_io_pending = 997;
constexpr uint32_t no_message = UINT32_MAX, wait_forever = UINT32_MAX;
constexpr uint64_t invalid_handle = UINT64_MAX;

// The name after \\.\mailslot\; a message to a whole domain, \\*\mailslot\, goes to the mailslot of this machine.
std::optional<std::u16string> mailslot_name(std::u16string_view path)
{
	for (const std::u16string_view prefix : {u"\\\\.\\mailslot\\", u"\\\\?\\mailslot\\", u"\\\\*\\mailslot\\", u"\\??\\mailslot\\"})
		if (path.size() > prefix.size() && equal_fold(path.substr(0, prefix.size()), prefix))
			return std::u16string(path.substr(prefix.size()));
	return std::nullopt;
}

std::string mailslot_address(const std::u16string &name)
{
	auto lower = to_utf8(name);
	for (auto &character : lower)
		character = char(std::tolower(static_cast<unsigned char>(character)));
	return "raven.mailslot." + prefix_tag() + "." + hex_text(name_hash(lower));
}

// One try at a read. The error and the size when it is over, nothing while there is no message. A message the buffer is too small for stays.
struct Outcome {
	uint32_t error = 0;
	uint64_t bytes = 0;
};

std::optional<Outcome> take(KernelContext &context, MailslotObject &slot, uint64_t buffer, uint32_t size)
{
	slot.collect();
	if (slot.messages.empty())
		return std::nullopt;
	const auto &message = slot.messages.front();
	if (message.size() > size)
		return Outcome{error_insufficient_buffer, 0};
	if (!message.empty())
		context.process.write_memory(buffer, message);
	const Outcome done{0, message.size()};
	slot.messages.pop_front();
	return done;
}

std::optional<std::chrono::steady_clock::time_point> deadline_of(const MailslotObject &slot)
{
	if (slot.timeout == wait_forever)
		return std::nullopt;
	return std::chrono::steady_clock::now() + std::chrono::milliseconds(slot.timeout);
}
