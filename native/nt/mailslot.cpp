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

void start_read(KernelContext &context, ApiCall &call, const std::shared_ptr<MailslotObject> &slot, uint64_t overlapped)
{
	const size_t width = call.pointer_width();
	const uint64_t buffer = call[1];
	const uint32_t size = call.u32(2);
	constexpr uint32_t status_pending = 0x103;
	call.store_pointer(overlapped, status_pending);
	call.store_pointer(overlapped + width, 0);
	if (const uint64_t event = call.load_pointer(overlapped + 2 * width + 8) & ~uint64_t(1))
		context.objects.set_event(event, false);
	auto waiting = std::make_shared<MailslotState::Waiting>();
	waiting->slot = slot;
	waiting->overlapped = overlapped;
	context.mailslots->waiting.push_back(waiting);
	context.reactor->add([&context, waiting, buffer, size, overlapped, width, deadline = deadline_of(*slot), port = slot->port, key = slot->key]() {
		const auto slot = waiting->slot.lock();
		std::optional<Outcome> done;
		if (waiting->cancelled || !slot)
			done = Outcome{error_aborted, 0};
		else if (!(done = take(context, *slot, buffer, size)) && deadline && std::chrono::steady_clock::now() >= *deadline)
			done = Outcome{error_sem_timeout, 0};
		if (!done)
			return false;
		std::erase(context.mailslots->waiting, waiting);
		finish_pending_io(context, slot ? slot->port : port, slot ? slot->key : key, overlapped, width, done->error, done->bytes);
		return true;
	}, slot->descriptor, short(POLLIN));
	call.fail(error_io_pending);
}

void read_message(KernelContext &context, ApiCall &call)
{
	const auto slot = context.objects.object_as<MailslotObject>(call[0]);
	const uint64_t counted = call[3], overlapped = call[4];
	if (!slot) {
		call.fail(error_access_denied);
		return;
	}
	if (!counted && !overlapped) {
		call.fail(error_invalid_parameter);
		return;
	}
	if (counted)
		call.store<uint32_t>(counted, 0);
	std::optional<Outcome> done = take(context, *slot, call[1], call.u32(2));
	if (!done && overlapped && slot->overlapped()) {
		start_read(context, call, slot, overlapped);
		return;
	}
	if (!done && slot->timeout) {
		const uint64_t buffer = call[1];
		const uint32_t size = call.u32(2);
		HostWait waiting;
		context.threads.block([&] {
			slot->collect();
			return !slot->messages.empty();
		}, deadline_of(*slot));
		done = take(context, *slot, buffer, size);
	}
	if (!done)
		done = Outcome{error_sem_timeout, 0};
	if (counted)
		call.store<uint32_t>(counted, uint32_t(done->bytes));
	if (done->error) {
		call.fail(done->error);
		return;
	}
	if (overlapped)
		complete_file_io(context, *slot, overlapped, call.pointer_width(), 0, done->bytes);
	call.ret(1);
}

void write_message(KernelContext &context, ApiCall &call)
{
	const auto writer = context.objects.object_as<MailslotWriter>(call[0]);
	const uint64_t counted = call[3], overlapped = call[4];
	if (!writer || !writer->writable()) {
		call.fail(error_access_denied);
		return;
	}
	if (!counted && !overlapped) {
		call.fail(error_invalid_parameter);
		return;
	}
	const uint32_t size = call.u32(2);
	const auto message = size ? call.read(call[1], size) : std::vector<uint8_t>();
	uint32_t error = 0;
	if (writer->descriptor < 0) {
		const auto slot = writer->slot.lock();
		if (!slot)
			error = error_handle_eof;
		else if (slot->largest && size > slot->largest)
			error = error_invalid_parameter;
		else
			slot->messages.push_back(message);
	} else {
		HostWait waiting;
		context.threads.block([&] {
			if (::send(writer->descriptor, message.data(), message.size(), MSG_DONTWAIT | MSG_NOSIGNAL) >= 0)
				return true;
			if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR || errno == ENOBUFS)
				return false;
			error = errno == EMSGSIZE ? error_invalid_parameter : error_handle_eof;
			return true;
		}, std::nullopt);
	}
	if (counted)
		call.store<uint32_t>(counted, error ? 0 : size);
	if (error) {
		call.fail(error);
		return;
	}
	if (overlapped)
		complete_file_io(context, *writer, overlapped, call.pointer_width(), 0, size);
	call.ret(1);
}

}

void MailslotObject::collect()
{
	std::vector<uint8_t> message;
	for (;;) {
		// The size of the next message, which a datagram socket tells without taking it.
		const ssize_t size = ::recv(descriptor, nullptr, 0, MSG_DONTWAIT | MSG_PEEK | MSG_TRUNC);
		if (size < 0)
			return;
		message.resize(size_t(size));
		if (::recv(descriptor, message.data(), message.size(), MSG_DONTWAIT) < 0)
			return;
		if (!largest || message.size() <= largest)
			messages.push_back(message);
	}
}

bool open_mailslot(KernelContext &context, ApiCall &call, std::u16string_view path, uint32_t access, uint32_t flags)
{
	const auto name = mailslot_name(path);
	if (!name)
		return false;
	const auto address = mailslot_address(*name);
	std::weak_ptr<MailslotObject> slot;
	if (const auto found = context.mailslots->slots.find(address); found != context.mailslots->slots.end())
		slot = found->second;
	int descriptor = -1;
	if (slot.expired()) {
		sockaddr_un storage;
		const auto length = local_socket_address(address, storage);
		descriptor = ::socket(AF_UNIX, SOCK_DGRAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
		if (descriptor < 0 || ::connect(descriptor, reinterpret_cast<const sockaddr *>(&storage), length)) {
			if (descriptor >= 0)
				::close(descriptor);
			call.fail(error_file_not_found, invalid_handle);
			return true;
		}
	}
	const auto made = context.objects.add_object(std::make_shared<MailslotWriter>(descriptor, std::move(slot), access, flags));
	if (made.status) {
		call.fail(error_not_enough_memory, invalid_handle);
		return true;
	}
	call.set_last_error(0);
	call.ret(made.value);
	return true;
}

bool transfer_mailslot(KernelContext &context, ApiCall &call, bool reading)
{
	if (!context.objects.object_as<MailslotObject>(call[0]) && !context.objects.object_as<MailslotWriter>(call[0]))
		return false;
	if (reading)
		read_message(context, call);
	else
		write_message(context, call);
	return true;
}

std::optional<bool> cancel_mailslot(KernelContext &context, uint64_t handle, uint64_t overlapped)
{
	const auto slot = context.objects.object_as<MailslotObject>(handle);
	if (!slot)
		return std::nullopt;
	bool found = false;
	for (const auto &waiting : context.mailslots->waiting)
		if (waiting->slot.lock() == slot && (!overlapped || waiting->overlapped == overlapped))
			waiting->cancelled = found = true;
	context.reactor->poll();
	return found;
}

void register_mailslot_api(ApiRegistry &registry, KernelContext &context)
{
	auto &objects = context.objects;
	registry.add("CreateMailslotW", 4, [&context, &objects](ApiCall &call) {
		const auto name = mailslot_name(call.wide(call[0], 260));
		if (!name) {
			call.fail(error_invalid_name, invalid_handle);
			return;
		}
		const auto address = mailslot_address(*name);
		auto &known = context.mailslots->slots[address];
		if (!known.expired()) {
			call.fail(error_already_exists, invalid_handle);
			return;
		}
		const int descriptor = ::socket(AF_UNIX, SOCK_DGRAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
		if (descriptor < 0 || bind_local_socket(descriptor, address)) {
			const uint32_t error = descriptor >= 0 && errno == EADDRINUSE ? error_already_exists : error_not_enough_memory;
			if (descriptor >= 0)
				::close(descriptor);
			call.fail(error, invalid_handle);
			return;
		}
		// A mailslot takes overlapped reads whatever it was made with: CreateMailslot has no flags to say it.
		const auto slot = std::make_shared<MailslotObject>(descriptor, call.u32(1), call.u32(2), 0x40000000U);
		const auto made = objects.add_object(slot);
		if (made.status) {
			call.fail(error_not_enough_memory, invalid_handle);
			return;
		}
		known = slot;
		// What other processes send is taken while the mailslot is there, as they would wait once the socket holds enough.
		context.reactor->add([held = std::weak_ptr<MailslotObject>(slot)] {
			const auto slot = held.lock();
			if (slot)
				slot->collect();
			return !slot;
		}, descriptor, short(POLLIN));
		if (inheritable_handle(call, call[3]))
			objects.set_inherit(made.value, true);
		call.set_last_error(0);
		call.ret(made.value);
	});
	registry.add("GetMailslotInfo", 5, [&objects](ApiCall &call) {
		const auto slot = objects.object_as<MailslotObject>(call[0]);
		if (!slot) {
			call.fail(error_invalid_handle);
			return;
		}
		slot->collect();
		const uint32_t values[] = {slot->largest, slot->messages.empty() ? no_message : uint32_t(slot->messages.front().size()), uint32_t(slot->messages.size()),
			slot->timeout};
		for (size_t index = 0; index < 4; ++index)
			if (call[index + 1])
				call.store<uint32_t>(call[index + 1], values[index]);
		call.ret(1);
	});
	registry.add("SetMailslotInfo", 2, [&objects](ApiCall &call) {
		const auto slot = objects.object_as<MailslotObject>(call[0]);
		if (!slot) {
			call.fail(error_invalid_handle);
			return;
		}
		slot->timeout = call.u32(1);
		call.ret(1);
	});
}

}
