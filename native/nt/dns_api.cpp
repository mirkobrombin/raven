#include "dns_message.h"
#include "host_resolver.h"
#include "kernel_context.h"
#include "sandbox.h"
#include "text.h"

#include <algorithm>
#include <cstring>

// The resolver of dnsapi.dll: queries, the records they answer with, and messages programs send on their own.

namespace raven {

namespace {

constexpr uint32_t error_out_of_memory = 14, error_invalid_parameter = 87, error_insufficient_buffer = 122, error_invalid_name = 123;
constexpr uint32_t refused = 9005, no_records = 9501, bad_packet = 9502, not_rfc_name = 9556, invalid_name_character = 9560, no_servers = 9852;

// The text of names and records, in the order of the values DNS_RECORD's flags have for them.
enum class Text { wide = 1, utf8 = 2, ansi = 3 };

std::string read_name(ApiCall &call, uint64_t address, Text text)
{
	if (!address)
		return {};
	if (text == Text::wide)
		return to_utf8(call.wide(address, 256));
	const auto name = call.narrow(address, 256);
	return text == Text::utf8 ? name : to_utf8(from_ansi(name, 1252));
}

// The records of an answer as a list of DNS_RECORD in one block, which DnsRecordListFree gives back.
class RecordList {
public:
	RecordList(ApiCall &call, Text text) : width(call.pointer_width()), text(text) {}

	void add(const dns::Record &record)
	{
		const size_t at = align();
		if (at)
			link(last, at);
		last = at;
		bytes.resize(at + 2 * width + 16);
		string(at + width, record.name);
		put(at + 2 * width, record.type, 2);
		put(at + 2 * width + 4, record.section | uint32_t(text) << 3, 4);
		put(at + 2 * width + 8, record.ttl, 4);
		const size_t size = fields(record);
		put(at + 2 * width + 2, size, 2);
		// The strings follow the data their addresses are in.
		for (const auto &[from, value] : strings)
			place(from, value);
		strings.clear();
	}
	uint64_t place(ApiCall &call, GuestAllocator &allocator)
	{
		const uint64_t block = allocator.allocate(bytes.size(), true);
		if (!block)
			return 0;
		for (const auto &[at, target] : links)
			put(at, block + target, width);
		call.write(block, bytes);
		return block;
	}

private:
	size_t align()
	{
		bytes.resize((bytes.size() + 7) / 8 * 8);
		return bytes.size();
	}
	void put(size_t at, uint64_t value, size_t size) { std::memcpy(bytes.data() + at, &value, size); }
	void link(size_t at, size_t target) { links.emplace_back(at, target); }
	void string(size_t at, const std::string &value) { strings.emplace_back(at, value); }
	void place(size_t from, const std::string &value)
	{
		link(from, align());
		if (text == Text::wide) {
			const auto wide = from_utf8(value) + u'\0';
			const auto *data = reinterpret_cast<const uint8_t *>(wide.data());
			bytes.insert(bytes.end(), data, data + wide.size() * 2);
		} else {
			const auto narrow = (text == Text::utf8 ? value : to_ansi(from_utf8(value), 1252)) + '\0';
			bytes.insert(bytes.end(), narrow.begin(), narrow.end());
		}
	}
	// The data of a record: the size it takes, without its strings.
	size_t fields(const dns::Record &record)
	{
		const size_t start = bytes.size();
		const auto numbers = [&](size_t size) {
			for (const auto value : record.numbers) {
				bytes.resize(bytes.size() + size);
				put(bytes.size() - size, value, size);
			}
		};
		if (record.type == dns::type_txt) {
			bytes.resize(start + width * (1 + std::max<size_t>(1, record.texts.size())));
			put(start, record.texts.size(), 4);
			for (size_t index = 0; index < record.texts.size(); ++index)
				string(start + width * (1 + index), record.texts[index]);
		} else if (dns::holds_names(record.type)) {
			bytes.resize(start + width * record.texts.size());
			for (size_t index = 0; index < record.texts.size(); ++index)
				string(start + width * index, record.texts[index]);
			numbers(record.type == dns::type_soa ? 4 : 2);
			bytes.resize((bytes.size() + 3) / 4 * 4);
		} else {
			// An address is there alone; data of a type nothing is known of comes after its length.
			if (record.type != dns::type_a && record.type != dns::type_aaaa) {
				bytes.resize(start + 4);
				put(start, record.data.size(), 4);
			}
			bytes.insert(bytes.end(), record.data.begin(), record.data.end());
		}
		return bytes.size() - start;
	}

	const size_t width;
	const Text text;
	size_t last = 0;
	std::vector<uint8_t> bytes;
	std::vector<std::pair<size_t, size_t>> links;
	std::vector<std::pair<size_t, std::string>> strings;
};

uint32_t give_records(ApiCall &call, GuestAllocator &allocator, const std::vector<dns::Record> &records, Text text, uint64_t &list)
{
	RecordList built(call, text);
	for (const auto &record : records)
		built.add(record);
	list = records.empty() ? 0 : built.place(call, allocator);
	return records.empty() || list ? 0 : error_out_of_memory;
}
