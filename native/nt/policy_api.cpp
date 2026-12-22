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

private:
	const size_t width;
	std::vector<uint8_t> fixed;
	std::vector<std::pair<size_t, std::vector<uint8_t>>> links;
};

void register_policy(ApiRegistry &registry, KernelContext &context, NativeRegistry &hive)
{
	auto &allocator = context.allocator;
	// LsaQueryInformationPolicy(policy, class, information): the machine belongs to no domain, so its accounts are its own.
	registry.add("LsaQueryInformationPolicy", 3, [&registry, &allocator](ApiCall &call) {
		constexpr uint32_t primary_domain = 3, account_domain = 5, server_role = 6, dns_domain = 12;
		if (!call[2]) {
			call.ret(status_invalid_parameter);
			return;
		}
		const auto name = call.lend(std::vector<uint8_t>(512)), size = call.lend({0, 1, 0, 0});
		serve(registry, call, "GetComputerNameW", {name, size});
		const auto computer = call.wide(name);
		PolicyBlock block(call.pointer_width());
		switch (call.u32(1)) {
		case primary_domain:
			block.text(u"WORKGROUP");
			block.pointer({});
			break;
		case account_domain:
			block.text(computer);
			block.pointer(make_sid(5, {21, 1000, 1000, 1000}));
			break;
		case server_role:
			block.pointer({});
			break;
		case dns_domain:
			block.text(u"WORKGROUP");
			block.text(u"");
			block.text(u"");
			block.bytes(16);
			block.pointer({});
			break;
		default:
			call.ret(status_access_denied);
			return;
		}
		const auto made = block.place(call, allocator);
		call.store_pointer(call[2], made);
		call.ret(made ? 0 : status_no_memory);
	});
	registry.add("LsaSetInformationPolicy", 3, [](ApiCall &call) { call.ret(status_access_denied); });
	registry.add("LsaEnumerateAccountRights", 4, [](ApiCall &call) { call.ret(status_not_found); });
	registry.add("LsaEnumerateAccountsWithUserRight", 4, [](ApiCall &call) { call.ret(status_no_more_entries); });
	// The secrets a program leaves with the system: sealed in the prefix's registry, where the next run finds them.
	const std::u16string secrets = u"SECURITY\\Policy\\Secrets";
	registry.add("LsaStorePrivateData", 3, [&hive, secrets](ApiCall &call) {
		const auto name = counted_text(call, call[1]);
		uint64_t key = 0;
		uint32_t disposition = 0;
		if (name.empty() || hive.create(0x80000002, secrets, key, disposition)) {
			call.ret(status_invalid_parameter);
			return;
		}
		uint32_t status = 0;
		if (call[2]) {
			const auto secret = counted_text(call, call[2]);
			const std::span plain(reinterpret_cast<const uint8_t *>(secret.data()), secret.size() * 2);
			status = hive.set(key, name, 3, seal_data(plain, {}));
		} else {
			status = hive.remove_value(key, name);
		}
		hive.close(key);
		call.ret(!status ? 0 : status == error_file_not_found ? status_not_found : status_access_denied);
	});
	registry.add("LsaRetrievePrivateData", 3, [&hive, &allocator, secrets](ApiCall &call) {
		uint64_t key = 0;
		uint32_t type = 0;
		std::vector<uint8_t> sealed;
		if (!hive.open(0x80000002, secrets, key)) {
			hive.query(key, counted_text(call, call[1]), type, sealed);
			hive.close(key);
		}
		const auto plain = sealed.empty() ? std::nullopt : open_data(sealed, {});
		if (!plain) {
			call.store_pointer(call[2], 0);
			call.ret(status_not_found);
			return;
		}
		std::u16string secret(plain->size() / 2, 0);
		std::memcpy(secret.data(), plain->data(), secret.size() * 2);
		PolicyBlock block(call.pointer_width());
		block.text(secret);
		const auto made = block.place(call, allocator);
		call.store_pointer(call[2], made);
		call.ret(made ? 0 : status_no_memory);
	});
}
