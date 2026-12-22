#include "kernel_context.h"
#include "prefix.h"
#include "protected_data.h"
#include "text.h"

#include <algorithm>
#include <chrono>
#include <cstring>
#include <fcntl.h>
#include <fstream>
#include <functional>
#include <sys/file.h>
#include <unistd.h>

// The credentials programs keep for the user (CredWrite and its family): one file of the prefix, sealed with the prefix's secret.

namespace raven {

namespace {

constexpr uint32_t error_invalid_parameter = 87, error_not_found = 1168;
constexpr uint32_t persist_session = 1, persist_enterprise = 3;

struct Credential {
	uint32_t flags = 0, type = 0, persist = 0;
	uint64_t written = 0;
	std::u16string target, comment, alias, user;
	std::vector<uint8_t> secret;
	struct Attribute { std::u16string keyword; uint32_t flags = 0; std::vector<uint8_t> value; };
	std::vector<Attribute> attributes;
	// The start of the computer a credential of the session belongs to; empty for one that outlives it.
	std::u16string session;
};

std::u16string this_session()
{
	std::ifstream file("/proc/sys/kernel/random/boot_id");
	std::string text;
	std::getline(file, text);
	return from_utf8(text);
}

// The file is a run of fields, each a 32-bit length and that many bytes; the numbers are fields of four or eight bytes.
struct Writer {
	std::vector<uint8_t> bytes;
	void field(const void *data, size_t size)
	{
		const uint32_t length = uint32_t(size);
		bytes.insert(bytes.end(), reinterpret_cast<const uint8_t *>(&length), reinterpret_cast<const uint8_t *>(&length) + 4);
		bytes.insert(bytes.end(), static_cast<const uint8_t *>(data), static_cast<const uint8_t *>(data) + size);
	}
	void number(uint64_t value) { field(&value, 8); }
	void text(const std::u16string &value) { field(value.data(), value.size() * 2); }
	void data(const std::vector<uint8_t> &value) { field(value.data(), value.size()); }
};

struct Reader {
	std::span<const uint8_t> bytes;
	std::vector<uint8_t> data()
	{
		uint32_t length;
		if (bytes.size() < 4)
			throw uint32_t(13);
		std::memcpy(&length, bytes.data(), 4);
		if (bytes.size() - 4 < length)
			throw uint32_t(13);
		std::vector<uint8_t> value(bytes.begin() + 4, bytes.begin() + 4 + length);
		bytes = bytes.subspan(4 + size_t(length));
		return value;
	}
	uint64_t number()
	{
		uint64_t value = 0;
		const auto field = data();
		std::memcpy(&value, field.data(), std::min<size_t>(field.size(), 8));
		return value;
	}
	std::u16string text()
	{
		const auto field = data();
		std::u16string value(field.size() / 2, u'\0');
		std::memcpy(value.data(), field.data(), value.size() * 2);
		return value;
	}
};

// The store, read when it is made and held against the other processes of the prefix until it goes.
class CredentialStore {
public:
	CredentialStore() : path(NativePrefix::from_environment().root() / "credentials.bin"), session(this_session())
	{
		const auto guard = path.string() + ".lock";
		lock = ::open(guard.c_str(), O_RDWR | O_CREAT | O_CLOEXEC, 0600);
		if (lock >= 0)
			::flock(lock, LOCK_EX);
		std::ifstream file(path, std::ios::binary);
		const std::vector<uint8_t> sealed{std::istreambuf_iterator<char>(file), {}};
		const auto plain = open_data(sealed, {});
		if (!plain)
			return;
		try {
			Reader reader{*plain};
			while (!reader.bytes.empty()) {
				Credential entry;
				entry.flags = uint32_t(reader.number());
				entry.type = uint32_t(reader.number());
				entry.persist = uint32_t(reader.number());
				entry.written = reader.number();
				for (auto *text : {&entry.target, &entry.comment, &entry.alias, &entry.user, &entry.session})
					*text = reader.text();
				entry.secret = reader.data();
				for (uint64_t count = reader.number(); count; --count) {
					auto keyword = reader.text();
					const auto flags = uint32_t(reader.number());
					entry.attributes.push_back({std::move(keyword), flags, reader.data()});
				}
				if (entry.session.empty() || entry.session == session)
					entries.push_back(std::move(entry));
			}
		} catch (const uint32_t &) {
		}
	}
	~CredentialStore()
	{
		if (lock >= 0)
			::close(lock);
	}
	CredentialStore(const CredentialStore &) = delete;
	CredentialStore &operator=(const CredentialStore &) = delete;

	std::vector<Credential>::iterator find(std::u16string_view target, uint32_t type)
	{
		return std::find_if(entries.begin(), entries.end(), [&](const Credential &entry) { return entry.type == type && equal_fold(entry.target, target); });
	}
	bool save() const
	{
		Writer writer;
		for (const auto &entry : entries) {
			for (const uint64_t number : {uint64_t(entry.flags), uint64_t(entry.type), uint64_t(entry.persist), entry.written})
				writer.number(number);
			for (const auto *text : {&entry.target, &entry.comment, &entry.alias, &entry.user, &entry.session})
				writer.text(*text);
			writer.data(entry.secret);
			writer.number(entry.attributes.size());
			for (const auto &attribute : entry.attributes) {
				writer.text(attribute.keyword);
				writer.number(attribute.flags);
				writer.data(attribute.value);
			}
		}
		const auto sealed = seal_data(writer.bytes, {});
		const auto next = path.string() + ".new";
		const int descriptor = ::open(next.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
		if (sealed.empty() || descriptor < 0)
			return false;
		const bool written = ::write(descriptor, sealed.data(), sealed.size()) == ssize_t(sealed.size());
		return !::close(descriptor) && written && !::rename(next.c_str(), path.c_str());
	}

	std::filesystem::path path;
	std::u16string session;
	std::vector<Credential> entries;

private:
	int lock = -1;
};

// Where the fields of a CREDENTIAL and of a CREDENTIAL_ATTRIBUTE sit for a pointer width.
struct Layout {
	explicit Layout(size_t width) : width(width) {}
	size_t width;
	size_t target = 8, comment = 8 + width, written = 8 + 2 * width, secret_size = 16 + 2 * width, secret = width == 4 ? 28 : 40,
		persist = secret + width, attribute_count = persist + 4, attributes = persist + 8, alias = attributes + width, user = alias + width,
		record = user + width;
	size_t attribute_flags = width, attribute_size = width + 4, attribute_value = width + 8, attribute = 2 * width + 8;
};

// Credentials laid out in one block of the program's memory, which CredFree gives back whole.
class Block {
public:
	Block(KernelContext &context, size_t width, bool wide) : context(context), layout(width), wide(wide) {}
	size_t reserve(size_t size)
	{
		bytes.resize((bytes.size() + 7) & ~size_t(7));
		const size_t at = bytes.size();
		bytes.resize(at + size);
		return at;
	}
	void number(size_t at, uint64_t value, size_t size) { std::memcpy(bytes.data() + at, &value, size); }
	// Puts the data at the end of the block and its address, known once the block is allocated, in the field.
	void point(size_t field, const void *data, size_t size)
	{
		const size_t at = reserve(size);
		if (size)
			std::memcpy(bytes.data() + at, data, size);
		pointers.push_back({field, at});
	}
	void text(size_t field, const std::u16string &value, bool always = false)
	{
		if (value.empty() && !always)
			return;
		if (wide)
			return point(field, value.c_str(), value.size() * 2 + 2);
		const auto narrow = to_ansi(value, context.launch.ansi_code_page);
		point(field, narrow.c_str(), narrow.size() + 1);
	}
	void refer(size_t field, size_t at) { pointers.push_back({field, at}); }
	size_t add(const Credential &entry)
	{
		const size_t at = reserve(layout.record);
		number(at, entry.flags, 4);
		number(at + 4, entry.type, 4);
		text(at + layout.target, entry.target, true);
		text(at + layout.comment, entry.comment);
		number(at + layout.written, entry.written, 8);
		number(at + layout.secret_size, entry.secret.size(), 4);
		if (!entry.secret.empty())
			point(at + layout.secret, entry.secret.data(), entry.secret.size());
		number(at + layout.persist, entry.persist, 4);
		number(at + layout.attribute_count, entry.attributes.size(), 4);
		text(at + layout.alias, entry.alias);
		text(at + layout.user, entry.user);
		if (entry.attributes.empty())
			return at;
		const size_t list = reserve(entry.attributes.size() * layout.attribute);
		refer(at + layout.attributes, list);
		for (size_t i = 0; i < entry.attributes.size(); ++i) {
			const auto &attribute = entry.attributes[i];
			const size_t record = list + i * layout.attribute;
			text(record, attribute.keyword, true);
			number(record + layout.attribute_flags, attribute.flags, 4);
			number(record + layout.attribute_size, attribute.value.size(), 4);
			point(record + layout.attribute_value, attribute.value.data(), attribute.value.size());
		}
		return at;
	}
	uint64_t give(ApiCall &call)
	{
		const auto base = context.allocator.allocate(bytes.size(), true);
		if (!base)
			throw uint32_t(8);
		for (const auto &[field, at] : pointers)
			number(field, base + at, layout.width);
		call.write(base, bytes);
		return base;
	}

	KernelContext &context;
	const Layout layout;

private:
	const bool wide;
	std::vector<uint8_t> bytes;
	std::vector<std::pair<size_t, size_t>> pointers;
};

}

void register_credential_api(ApiRegistry &registry, KernelContext &context)
{
	const auto text_at = [&context](const ApiCall &call, uint64_t address, bool wide) {
		return !address ? std::u16string() : wide ? call.wide(address) : from_ansi(call.narrow(address), context.launch.ansi_code_page);
	};
	const auto guarded = [](ApiCall &call, const std::function<void()> &body) {
		try {
			body();
		} catch (const uint32_t &error) {
			call.fail(error);
		}
	};
	for (const bool wide : {true, false}) {
		// CredRead(target, type, flags, credential)
		registry.add(wide ? "CredReadW" : "CredReadA", 4, [=, &context](ApiCall &call) {
			guarded(call, [&] {
				if (!call[0] || !call[3] || !call.u32(1) || call.u32(2))
					throw error_invalid_parameter;
				CredentialStore store;
				const auto found = store.find(text_at(call, call[0], wide), call.u32(1));
				call.store_pointer(call[3], 0);
				if (found == store.entries.end())
					throw error_not_found;
				Block block(context, call.pointer_width(), wide);
				block.add(*found);
				call.store_pointer(call[3], block.give(call));
				call.ret(1);
			});
		});
		// CredEnumerate(filter, flags, count, credentials): every credential whose target the filter names, a trailing star standing for
		// anything; every one of the user's without a filter.
		registry.add(wide ? "CredEnumerateW" : "CredEnumerateA", 4, [=, &context](ApiCall &call) {
			guarded(call, [&] {
				if (!call[2] || !call[3])
					throw error_invalid_parameter;
				if (call.u32(1) > 1 || (call.u32(1) && call[0]))
					throw uint32_t(1004);  // ERROR_INVALID_FLAGS
				auto filter = text_at(call, call[0], wide);
				const bool open = !call[0] || filter.ends_with(u'*');
				if (filter.ends_with(u'*'))
					filter.pop_back();
				CredentialStore store;
				std::erase_if(store.entries, [&](const Credential &entry) {
					return open ? !equal_fold(entry.target.substr(0, filter.size()), filter) : !equal_fold(entry.target, filter);
				});
				call.store<uint32_t>(call[2], uint32_t(store.entries.size()));
				call.store_pointer(call[3], 0);
				if (store.entries.empty())
					throw error_not_found;
				Block block(context, call.pointer_width(), wide);
				const size_t list = block.reserve(store.entries.size() * call.pointer_width());
				for (size_t i = 0; i < store.entries.size(); ++i)
					block.refer(list + i * call.pointer_width(), block.add(store.entries[i]));
				call.store_pointer(call[3], block.give(call));
				call.ret(1);
			});
		});
		registry.add(wide ? "CredDeleteW" : "CredDeleteA", 3, [=](ApiCall &call) {
			guarded(call, [&] {
				if (!call[0] || !call.u32(1) || call.u32(2))
					throw error_invalid_parameter;
				CredentialStore store;
				const auto found = store.find(text_at(call, call[0], wide), call.u32(1));
				if (found == store.entries.end())
					throw error_not_found;
				store.entries.erase(found);
				if (!store.save())
					throw uint32_t(5);
				call.ret(1);
			});
		});
	}
	registry.add("CredFree", 1, [&context](ApiCall &call) {
		if (call[0])
			context.allocator.release(call[0]);
	});
	// CredWrite(credential, flags): replaces the credential of the same target and type; CRED_PRESERVE_CREDENTIAL_BLOB (1) keeps its secret.
	for (const bool wide : {true, false})
		registry.add(wide ? "CredWriteW" : "CredWriteA", 2, [=](ApiCall &call) {
			guarded(call, [&] {
				const Layout layout(call.pointer_width());
				if (!call[0] || call.u32(1) > 1)
					throw call[0] ? uint32_t(1004) : error_invalid_parameter;
				const uint64_t from = call[0];
				const auto text = [&](size_t field) { return text_at(call, call.load_pointer(from + field), wide); };
				Credential entry;
				entry.flags = call.load<uint32_t>(from);
				entry.type = call.load<uint32_t>(from + 4);
				entry.persist = call.load<uint32_t>(from + layout.persist);
				entry.target = text(layout.target);
				entry.comment = text(layout.comment);
				entry.alias = text(layout.alias);
				entry.user = text(layout.user);
				const auto size = call.load<uint32_t>(from + layout.secret_size), count = call.load<uint32_t>(from + layout.attribute_count);
				if (entry.target.empty() || !entry.type || entry.type > 7 || !entry.persist || entry.persist > persist_enterprise || count > 64)
					throw error_invalid_parameter;
				if (size > 2560)
					throw uint32_t(1783);  // RPC_X_BAD_STUB_DATA, past CRED_MAX_CREDENTIAL_BLOB_SIZE
				if (size)
					entry.secret = call.read(call.load_pointer(from + layout.secret), size);
				for (uint32_t i = 0; i < count; ++i) {
					const uint64_t at = call.load_pointer(from + layout.attributes) + i * layout.attribute;
					const auto length = call.load<uint32_t>(at + layout.attribute_size);
					if (length > 256)
						throw error_invalid_parameter;
					entry.attributes.push_back({text_at(call, call.load_pointer(at), wide), call.load<uint32_t>(at + layout.attribute_flags),
						length ? call.read(call.load_pointer(at + layout.attribute_value), length) : std::vector<uint8_t>()});
				}
				const auto now = std::chrono::system_clock::now().time_since_epoch();
				entry.written = filetime_epoch_offset + uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(now).count()) / 100;
				CredentialStore store;
				if (entry.persist == persist_session)
					entry.session = store.session;
				const auto found = store.find(entry.target, entry.type);
				if (call.u32(1)) {
					if (found == store.entries.end())
						throw error_not_found;
					entry.secret = found->secret;
				}
				if (found == store.entries.end())
					store.entries.push_back(std::move(entry));
				else
					*found = std::move(entry);
				if (!store.save())
					throw uint32_t(5);
				call.ret(1);
			});
		});
	// CredGetSessionTypes(count, persistence): how long a credential of each type may be kept.
	registry.add("CredGetSessionTypes", 2, [](ApiCall &call) {
		if (!call[1]) {
			call.fail(error_invalid_parameter);
			return;
		}
		for (uint32_t type = 0; type < std::min<uint32_t>(call.u32(0), 8); ++type)
			call.store<uint32_t>(call[1] + type * 4, type ? persist_enterprise : 0);
		call.ret(1);
	});
	// No user name here is a certificate or another credential written as text.
	for (const auto *name : {"CredIsMarshaledCredentialW", "CredIsMarshaledCredentialA"})
		registry.add(name, 1, [](ApiCall &call) { call.fail(error_invalid_parameter); });
}

}
