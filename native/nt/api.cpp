#include "api.h"

#include <array>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <new>
#include <stdexcept>
#include <system_error>

namespace raven {

namespace {

bool memory_error(const std::runtime_error &failure)
{
	const std::string_view message = failure.what();
	return message.find("readable") != message.npos || message.find("writable") != message.npos;
}

}

uint32_t windows_error(int error)
{
	switch (error) {
	case ENOENT: return 2;
	case ENOTDIR: return 3;
	case EACCES: case EPERM: case EROFS: case EISDIR: return 5;
	case EEXIST: return 80;
	case ENOTEMPTY: return 145;
	case ENOSPC: case EDQUOT: return 112;
	case EMFILE: case ENFILE: return 4;
	case ENAMETOOLONG: return 206;
	case EXDEV: return 17;
	case EBUSY: case ETXTBSY: return 32;
	case EINVAL: return 87;
	case EBADF: return 6;
	default: return 31;
	}
}

std::optional<uint32_t> call_failure(const std::exception &failure, std::string_view name)
{
	std::optional<uint32_t> error;
	if (const auto *system = dynamic_cast<const std::system_error *>(&failure))
		error = windows_error(system->code().value());
	else if (dynamic_cast<const std::bad_alloc *>(&failure) || dynamic_cast<const std::length_error *>(&failure))
		error = 8;
	else if (dynamic_cast<const std::out_of_range *>(&failure))
		error = 1359;
	else if (const auto *runtime = dynamic_cast<const std::runtime_error *>(&failure); runtime && memory_error(*runtime))
		return 998;
	if (error)
		std::fprintf(stderr, "raven: %.*s failed: %s\n", int(name.size()), name.data(), failure.what());
	return error;
}

ApiCall::ApiCall(NativeProcess &process, NativeEnvironment &environment, std::vector<uint64_t> arguments)
	: process(process), environment(environment), arguments(std::move(arguments)) {}

ApiCall ApiCall::with(std::vector<uint64_t> words) const
{
	ApiCall made = *this;
	made.arguments = std::move(words);
	made.result = 0;
	made.declined_call = false;
	made.inner_call = true;
	return made;
}

// Loans lie where no guest has memory, each in a range of its own so that running past one never reaches another.
static constexpr uint64_t first_loan = 0xff00000000000000ULL, loan_range = 0x100000000ULL;

uint64_t ApiCall::lend(std::vector<uint8_t> bytes)
{
	if (!loans)
		loans = std::make_shared<std::vector<std::vector<uint8_t>>>();
	loans->push_back(std::move(bytes));
	return first_loan + (loans->size() - 1) * loan_range;
}

uint8_t *ApiCall::lent_at(uint64_t address, size_t size) const
{
	if (address < first_loan || !loans)
		return nullptr;
	const uint64_t index = (address - first_loan) / loan_range, offset = (address - first_loan) % loan_range;
	if (index >= loans->size() || offset > (*loans)[index].size() || size > (*loans)[index].size() - offset)
		throw ApiFault{};
	return (*loans)[index].data() + offset;
}

size_t ApiCall::readable(uint64_t address, size_t wanted) const
{
	if (!lent_at(address, 1))
		return wanted;
	return std::min<size_t>(wanted, lent(address).size() - (address - first_loan) % loan_range);
}

std::span<const uint8_t> ApiCall::lent(uint64_t address) const
{
	return loans->at((address - first_loan) / loan_range);
}

void ApiCall::fail(uint32_t error, uint64_t value)
{
	set_last_error(error);
	result = value;
}

uint32_t ApiCall::last_error() const
{
	if (alone) {
		const auto error = environment.own_last_error();
		if (!error)
			throw ApiNeedsTurn{};
		return *error;
	}
	return environment.last_error();
}

std::string describe_text(NativeProcess &process, uint64_t address)
{
	if (address < 0x10000 || address >= 0x800000000000ULL)
		return {};
	try {
		const auto rest = std::min<uint64_t>(1000, 4096 - (address & 4095));
		auto bytes = process.read_memory(address, rest);
		// A text goes on in the next page, when there is one.
		if (rest < 1000)
			try {
				const auto more = process.read_memory(address + rest, 1000 - rest);
				bytes.insert(bytes.end(), more.begin(), more.end());
			} catch (const std::runtime_error &) {
			}
		if (bytes.size() < 4)
			return {};
		const bool wide = bytes[1] == 0 && bytes[0] >= 32 && bytes[0] < 127 && bytes[2] >= 32 && bytes[2] < 127 && bytes[3] == 0;
		std::string text;
		for (size_t at = 0; at + (wide ? 1 : 0) < bytes.size(); at += wide ? 2 : 1) {
			const auto character = bytes[at];
			if (character == 0 && (!wide || bytes[at + 1] == 0))
				break;
			// Log lines end in a newline: a text may stop at the first character that is not printable.
			if (character < 32 || character > 126 || (wide && bytes[at + 1])) {
				if (character == '\r' || character == '\n')
					break;
				return text.size() >= 8 ? text : std::string();
			}
			text.push_back(char(character));
		}
		return text.size() >= 3 ? text : std::string();
	} catch (const std::runtime_error &) {
		return {};
	}
}

void ApiCall::store_pointer(uint64_t address, uint64_t value) const
{
	if (process.mode() == NativeMode::x86)
		store<uint32_t>(address, uint32_t(value));
	else
		store<uint64_t>(address, value);
}

uint64_t ApiCall::load_pointer(uint64_t address) const
{
	return process.mode() == NativeMode::x86 ? uint64_t(load<uint32_t>(address)) : load<uint64_t>(address);
}

size_t ApiCall::pointer_width() const
{
	return process.mode() == NativeMode::x86 ? 4 : 8;
}

void ApiCall::set_last_error(uint32_t error)
{
	if (alone) {
		if (!environment.set_own_last_error(error))
			throw ApiNeedsTurn{};
		return;
	}
	environment.set_last_error(error);
}

std::vector<uint8_t> ApiCall::read(uint64_t address, size_t size) const
{
	if (!size)
		return {};
	if (const auto *loan = lent_at(address, size))
		return {loan, loan + size};
	if (alone) {
		std::vector<uint8_t> bytes(size);
		if (!process.read_alone(address, bytes.data(), size))
			throw ApiNeedsTurn{};
		return bytes;
	}
	try {
		return process.read_memory(address, size);
	} catch (const std::runtime_error &failure) {
		if (!memory_error(failure))
			throw;
		static const bool traced = std::getenv("RAVEN_TRACE_FAIL") != nullptr;
		if (traced)
			std::fprintf(stderr, "raven: %s reads %zu bytes at %llx\n", api_in_progress, size, static_cast<unsigned long long>(address));
		throw ApiFault{};
	}
}

void ApiCall::read_into(uint64_t address, void *into, size_t size) const
{
	if (!size)
		return;
	if (const auto *loan = lent_at(address, size)) {
		std::memcpy(into, loan, size);
		return;
	}
	if (alone) {
		if (!process.read_alone(address, into, size))
			throw ApiNeedsTurn{};
		return;
	}
	const auto bytes = read(address, size);
	std::memcpy(into, bytes.data(), size);
}

void ApiCall::write(uint64_t address, std::span<const uint8_t> bytes) const
{
	if (bytes.empty())
		return;
	if (auto *loan = lent_at(address, bytes.size())) {
		std::memcpy(loan, bytes.data(), bytes.size());
		return;
	}
	if (alone) {
		if (!process.write_alone(address, bytes.data(), bytes.size()))
			throw ApiNeedsTurn{};
		return;
	}
	try {
		process.write_memory(address, bytes);
	} catch (const std::runtime_error &failure) {
		if (!memory_error(failure))
			throw;
		static const bool traced = std::getenv("RAVEN_TRACE_FAIL") != nullptr;
		if (traced)
			std::fprintf(stderr, "raven: %s writes %zu bytes at %llx\n", api_in_progress, bytes.size(), static_cast<unsigned long long>(address));
		throw ApiFault{};
	}
}

// A string longer than its caller allows fails the call as a fault does; RAVEN_TRACE_FAIL tells the two apart.
static void trace_long_string(uint64_t address, size_t limit)
{
	static const bool traced = std::getenv("RAVEN_TRACE_FAIL") != nullptr;
	if (traced)
		std::fprintf(stderr, "raven: %s reads a string longer than %zu characters at %llx\n", api_in_progress, limit,
			static_cast<unsigned long long>(address));
}

std::u16string ApiCall::wide(uint64_t address, size_t limit) const
{
	std::u16string text;
	// Read page-bounded chunks so a string ending just before unmapped memory is still readable.
	while (text.size() <= limit) {
		const uint64_t at_address = address + text.size() * 2;
		const size_t room = readable(at_address, 4096 - at_address % 4096);
		// A character that lies across two pages is read whole. Most text is short, so little is read at first.
		std::array<uint8_t, 4096> bytes;
		const size_t size = std::max<size_t>(std::min<size_t>(room, text.empty() ? 256 : bytes.size()) & ~size_t(1), 2);
		read_into(at_address, bytes.data(), size);
		for (size_t at = 0; at < size; at += 2) {
			const char16_t character = char16_t(bytes[at] | bytes[at + 1] << 8);
			if (!character)
				return text;
			text.push_back(character);
		}
	}
	trace_long_string(address, limit);
	throw ApiFault{};
}

std::string ApiCall::narrow(uint64_t address, size_t limit) const
{
	std::string text;
	while (text.size() <= limit) {
		const size_t room = readable(address + text.size(), 4096 - (address + text.size()) % 4096);
		std::array<uint8_t, 4096> bytes;
		const size_t size = std::min<size_t>(room, text.empty() ? 256 : bytes.size());
		read_into(address + text.size(), bytes.data(), size);
		for (size_t at = 0; at < size; ++at) {
			if (!bytes[at])
				return text;
			text.push_back(char(bytes[at]));
		}
	}
	trace_long_string(address, limit);
	throw ApiFault{};
}

std::u16string ApiCall::counted(uint64_t address, size_t length) const
{
	const auto bytes = read(address, length * 2);
	std::u16string text(length, 0);
	std::memcpy(text.data(), bytes.data(), bytes.size());
	return text;
}

size_t ApiCall::put_wide(uint64_t address, std::u16string_view text, size_t capacity) const
{
	if (capacity > text.size()) {
		std::vector<uint8_t> bytes((text.size() + 1) * 2);
		std::memcpy(bytes.data(), text.data(), text.size() * 2);
		write(address, bytes);
	}
	return text.size();
}

size_t ApiCall::put_narrow(uint64_t address, std::string_view text, size_t capacity) const
{
	if (capacity > text.size()) {
		std::vector<uint8_t> bytes(text.size() + 1);
		std::memcpy(bytes.data(), text.data(), text.size());
		write(address, bytes);
	}
	return text.size();
}

void ApiRegistry::add(std::string_view name, uint32_t arguments, ApiHandler handler)
{
	if (!entries.emplace(std::string(name), Entry{arguments, std::move(handler), adding_kernel, adding_desktop}).second)
		throw std::runtime_error("native API registered twice: " + std::string(name));
}

void ApiRegistry::wrap(std::string_view name, uint32_t arguments, std::function<void(ApiCall &, const ApiHandler &)> handler)
{
	auto &entry = entries.try_emplace(std::string(name), Entry{arguments, nullptr, adding_kernel, adding_desktop}).first->second;
	auto previous = entry.handler ? std::move(entry.handler) : ApiHandler([](ApiCall &call) {
		if (call.inner())
			throw ApiDeclined{};
		call.decline();
	});
	entry.handler = [previous = std::move(previous), handler = std::move(handler)](ApiCall &call) { handler(call, previous); };
}

struct ApiRegistry::Later {
	bool (*named)(std::string_view name);
	std::function<void(ApiRegistry &)> fill;
	std::once_flag filled;
	ApiRegistry registry;
};

void ApiRegistry::later(bool (*named)(std::string_view name), std::function<void(ApiRegistry &)> fill)
{
	if (late)
		throw std::logic_error("a registry keeps one family of calls for later");
	late = std::make_shared<Later>();
	late->named = named;
	late->fill = std::move(fill);
	late->registry.adding_kernel = adding_kernel;
	late->registry.adding_desktop = adding_desktop;
}

const ApiRegistry::Entry *ApiRegistry::entry(std::string_view name) const
{
	if (const auto found = entries.find(name); found != entries.end())
		return &found->second;
	if (!late || !late->named(name))
		return nullptr;
	std::call_once(late->filled, [&] { late->fill(late->registry); });
	return late->registry.entry(name);
}

bool ApiRegistry::kernel(std::string_view name) const
{
	const auto *found = entry(name);
	return found && found->kernel;
}

bool ApiRegistry::desktop(std::string_view name) const
{
	const auto *found = entry(name);
	return found && found->desktop;
}

std::optional<std::pair<uint32_t,ApiHandler>> ApiRegistry::find(std::string_view name) const
{
	const auto *found = entry(name);
	if (!found)
		return std::nullopt;
	return std::make_pair(found->arguments, found->handler);
}

const ApiHandler &ApiRegistry::handler(std::string_view name) const
{
	const auto *found = entry(name);
	if (!found)
		throw std::logic_error("no handler is registered for " + std::string(name));
	return found->handler;
}

thread_local const char *api_in_progress = "";

bool ApiRegistry::dispatch(NativeProcess &process, NativeEnvironment &environment, std::string_view name, bool widen_handles) const
{
	const auto found = entries.find(name);
	if (found == entries.end())
		return entry(name) && late->registry.dispatch(process, environment, name, widen_handles);
	auto words = process.api_arguments(found->second.arguments);
	if (widen_handles)
		for (auto &word : words)
			if (word == 0xffffffffULL || word == 0xfffffffeULL)
				word |= 0xffffffff00000000ULL;
	ApiCall call(process, environment, std::move(words));
	api_in_progress = found->first.c_str();
	try {
		found->second.handler(call);
	} catch (const ApiFault &) {
		static const bool traced = std::getenv("RAVEN_TRACE_FAIL") != nullptr;
		if (traced) {
			std::fprintf(stderr, "raven: %s read memory the guest does not own, arguments", found->first.c_str());
			for (size_t index = 0; index < found->second.arguments; ++index)
				std::fprintf(stderr, " %llx", (unsigned long long)call[index]);
			std::fprintf(stderr, "\n");
		}
		call.fail(998);
	} catch (const uint32_t &error) {
		// The window and drawing layers report a bad handle or argument by throwing the Windows error: the call fails with it.
		call.fail(error);
	} catch (const ApiDeclined &) {
		return false;
	} catch (const std::exception &failure) {
		const auto error = call_failure(failure, name);
		if (!error)
			throw;
		call.fail(*error);
	}
	if (call.declined())
		return false;
	process.return_api(call.result);
	return true;
}

}
