#include "kernel_context.h"
#include "prefix.h"
#include "protected_data.h"
#include "text.h"

#include <algorithm>
#include <chrono>
#include <cstring>
#include <fcntl.h>
#include <fstream>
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

}

}
