#include "dns_message.h"
#include "host_resolver.h"
#include "kernel_context.h"
#include "sandbox.h"
#include "text.h"

#include <algorithm>
#include <array>
#include <cstring>
#include <optional>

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
	return text == Text::utf8 ? name : to_utf8(from_ansi(name, system_ansi_page()));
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
			const auto narrow = (text == Text::utf8 ? value : to_ansi(from_utf8(value), system_ansi_page())) + '\0';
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

// The records of a program's list, up to one that has the program's own mistake of leading back.
std::vector<dns::Record> read_records(ApiCall &call, uint64_t list)
{
	constexpr size_t most = 4096;
	const size_t width = call.pointer_width();
	std::vector<dns::Record> records;
	for (; list && records.size() < most; list = call.load_pointer(list)) {
		const uint32_t flags = call.load<uint32_t>(list + 2 * width + 4), set = flags >> 3 & 3;
		const Text text = set ? Text(set) : Text::ansi;
		const uint64_t data = list + 2 * width + 16;
		dns::Record record;
		record.name = read_name(call, call.load_pointer(list + width), text);
		record.type = call.load<uint16_t>(list + 2 * width);
		record.section = uint8_t(flags & 3);
		record.ttl = call.load<uint32_t>(list + 2 * width + 8);
		const size_t size = call.load<uint16_t>(list + 2 * width + 2);
		if (record.type == dns::type_txt) {
			const uint32_t count = std::min(call.load<uint32_t>(data), 65535U);
			for (uint32_t index = 0; index < count; ++index) {
				const auto address = call.load_pointer(data + width * (1 + index));
				record.texts.push_back(text == Text::wide ? to_utf8(call.wide(address)) : text == Text::utf8 ? call.narrow(address) :
					to_utf8(from_ansi(call.narrow(address), system_ansi_page())));
			}
		} else if (dns::holds_names(record.type)) {
			const bool authority = record.type == dns::type_soa;
			const size_t names = authority ? 2 : 1, numbers = authority ? 5 : record.type == dns::type_mx ? 1 : record.type == dns::type_srv ? 3 : 0;
			for (size_t index = 0; index < names; ++index)
				record.texts.push_back(read_name(call, call.load_pointer(data + width * index), text));
			for (size_t index = 0; index < numbers; ++index)
				record.numbers.push_back(authority ? call.load<uint32_t>(data + 2 * width + 4 * index) : call.load<uint16_t>(data + width + 2 * index));
		} else if (record.type == dns::type_a || record.type == dns::type_aaaa) {
			record.data = call.read(data, size);
		} else if (size >= 4) {
			record.data = call.read(data + 4, std::min<size_t>(call.load<uint32_t>(data), 65535));
		}
		records.push_back(std::move(record));
	}
	return records;
}

uint32_t give_records(ApiCall &call, GuestAllocator &allocator, const std::vector<dns::Record> &records, Text text, uint64_t &list)
{
	RecordList built(call, text);
	for (const auto &record : records)
		built.add(record);
	list = records.empty() ? 0 : built.place(call, allocator);
	return records.empty() || list ? 0 : error_out_of_memory;
}

// What the name servers answer, or the host's own files where they know nothing of a name.
uint32_t ask(const std::string &name, uint16_t type, std::vector<dns::Record> &records)
{
	if (dns::encode_name(name).empty())
		return invalid_name_character;
	dns::Answer answer{no_servers, {}};
	if (sandbox().network())
		answer = dns::query(name, type);
	records = std::move(answer.message.records);
	const bool answered = std::any_of(records.begin(), records.end(), [](const auto &record) { return record.section == 1; });
	if (answer.status || !answered) {
		if (type == dns::type_a)
			if (const auto found = resolve_host(name); !found.error) {
				records.clear();
				for (const auto address : found.addresses) {
					dns::Record record;
					record.name = name;
					record.type = type;
					record.section = 1;
					record.data.resize(4);
					std::memcpy(record.data.data(), &address, 4);
					records.push_back(std::move(record));
				}
				return 0;
			}
		records.clear();
		return answer.status ? answer.status : no_records;
	}
	return 0;
}

// Names are letters, digits and hyphens between dots; other characters work but are no host names.
uint32_t validate_name(const std::string &name, uint32_t format)
{
	constexpr uint32_t domain = 0, domain_label = 1, host_full = 2, host_label = 3, wildcard = 4, service = 5;
	if (name.empty() || format > service)
		return name.empty() ? error_invalid_name : error_invalid_parameter;
	if (dns::encode_name(name).empty())
		return error_invalid_name;
	const auto dot = name.find('.');
	if ((format == domain_label || format == host_label) && dot != name.npos)
		return error_invalid_name;
	auto rest = name;
	if (format == wildcard) {
		if (!name.starts_with("*") || (name.size() > 1 && name[1] != '.'))
			return invalid_name_character;
		rest.erase(0, 1);
	} else if (format == service) {
		if (!name.starts_with('_'))
			return invalid_name_character;
	}
	if (rest.find_first_of(" {|}~[\\]^':;<=>?@!\"#$%`()+/,*&") != rest.npos)
		return invalid_name_character;
	const bool plain = std::all_of(rest.begin(), rest.end(), [](char character) {
		return (character >= '0' && character <= '9') || (character >= 'a' && character <= 'z') || (character >= 'A' && character <= 'Z') || character == '-' || character == '.';
	});
	const bool numeric = rest.find_first_not_of("0123456789") == rest.npos;
	return plain && !(numeric && (format == domain || format == host_full || format == host_label)) ? 0 : not_rfc_name;
}

// Without case and without the dot that ends a full name.
bool same_name(std::string first, std::string second)
{
	for (auto *name : {&first, &second})
		if (name->ends_with('.'))
			name->pop_back();
	return equal_fold(from_utf8(first), from_utf8(second));
}

void register_queries(ApiRegistry &registry, GuestAllocator &allocator)
{
	for (const auto &[name, text] : {std::pair<const char *, Text>{"DnsQuery_W", Text::wide}, {"DnsQuery_UTF8", Text::utf8}, {"DnsQuery_A", Text::ansi}})
		// DnsQuery(name, type, options, servers, records, reserved)
		registry.add(name, 6, [&allocator, text](ApiCall &call) {
			if (call[4])
				call.store_pointer(call[4], 0);
			if (!call[0]) {
				call.ret(error_invalid_parameter);
				return;
			}
			std::vector<dns::Record> records;
			uint32_t status = ask(read_name(call, call[0], text), uint16_t(call.u32(1)), records);
			uint64_t list = 0;
			if (!status && call[4]) {
				status = give_records(call, allocator, records, text, list);
				call.store_pointer(call[4], list);
			}
			call.ret(status);
		});
	// DnsQueryEx(request, result, cancel) answers at once, so the routine for a later answer is not called.
	registry.add("DnsQueryEx", 3, [&allocator](ApiCall &call) {
		if (!call[0] || !call[1]) {
			call.ret(error_invalid_parameter);
			return;
		}
		const size_t width = call.pointer_width();
		std::vector<dns::Record> records;
		uint32_t status = ask(read_name(call, call.load_pointer(call[0] + width), Text::wide), call.load<uint16_t>(call[0] + 2 * width), records);
		uint64_t list = 0;
		if (!status)
			status = give_records(call, allocator, records, Text::wide, list);
		call.store<uint32_t>(call[1] + 4, status);
		call.store_pointer(call[1] + 16, list);
		call.ret(status);
	});
	registry.add("DnsCancelQuery", 1, [](ApiCall &call) { call.ret(call[0] ? 0 : error_invalid_parameter); });
	for (const char *name : {"DnsFree", "DnsRecordListFree"})
		registry.add(name, 2, [&allocator](ApiCall &call) {
			if (call[0])
				allocator.release(call[0]);
		});
	// Nothing is kept of earlier answers here.
	registry.add("DnsFlushResolverCache", 0, [](ApiCall &call) { call.ret(1); });
	for (const char *name : {"DnsFlushResolverCacheEntry_W", "DnsFlushResolverCacheEntry_A", "DnsFlushResolverCacheEntry_UTF8"})
		registry.add(name, 1, [](ApiCall &call) { call.ret(call[0] != 0); });
	registry.add("DnsGetCacheDataTable", 1, [](ApiCall &call) {
		if (call[0])
			call.store_pointer(call[0], 0);
		call.ret(0);
	});
	// The records of a zone are its server's to change.
	registry.add("DnsModifyRecordsInSet_W", 6, [](ApiCall &call) { call.ret(refused); });
	registry.add("DnsReplaceRecordSetW", 5, [](ApiCall &call) { call.ret(refused); });
}

// The same name, type and data, whatever the section and the time a record is kept; the texts of a text record count to the letter.
bool same_record(const dns::Record &first, const dns::Record &second)
{
	if (first.type != second.type || first.numbers != second.numbers || first.data != second.data || !same_name(first.name, second.name))
		return false;
	if (first.type == dns::type_txt)
		return first.texts == second.texts;
	return std::equal(first.texts.begin(), first.texts.end(), second.texts.begin(), second.texts.end(), same_name);
}

void register_records(ApiRegistry &registry, GuestAllocator &allocator)
{
	registry.add("DnsRecordCompare", 2, [](ApiCall &call) {
		auto first = read_records(call, call[0]), second = read_records(call, call[1]);
		call.ret(!first.empty() && !second.empty() && same_record(first.front(), second.front()));
	});
	// DnsRecordSetCompare(first, second, what only the first has, what only the second has)
	registry.add("DnsRecordSetCompare", 4, [&allocator](ApiCall &call) {
		const std::array lists{read_records(call, call[0]), read_records(call, call[1])};
		const auto only_in = [](const std::vector<dns::Record> &one, const std::vector<dns::Record> &other) {
			std::vector<dns::Record> left;
			for (const auto &record : one)
				if (std::none_of(other.begin(), other.end(), [&](const auto &known) { return same_record(record, known); }))
					left.push_back(record);
			return left;
		};
		bool same = !lists[0].empty() || !lists[1].empty();
		for (size_t side = 0; side < 2; ++side) {
			const auto left = only_in(lists[side], lists[1 - side]);
			same = same && left.empty();
			if (!call[2 + side])
				continue;
			uint64_t list = 0;
			if (!left.empty())
				give_records(call, allocator, left, Text(std::max(1U, call.load<uint32_t>(call[side] + 2 * call.pointer_width() + 4) >> 3 & 3)), list);
			call.store_pointer(call[2 + side], list);
		}
		call.ret(same);
	});
	// Cuts a list after the records of its first name and type, and gives the rest.
	registry.add("DnsRecordSetDetach", 1, [](ApiCall &call) {
		const auto records = read_records(call, call[0]);
		uint64_t at = call[0];
		for (size_t index = 1; index < records.size(); ++index) {
			const uint64_t next = call.load_pointer(at);
			if (records[index].type != records[0].type || !same_name(records[index].name, records[0].name)) {
				call.store_pointer(at, 0);
				call.ret(next);
				return;
			}
			at = next;
		}
		call.ret(0);
	});
}

void register_messages(ApiRegistry &registry, GuestAllocator &allocator)
{
	for (const auto &[suffix, text] : {std::pair<const char *, Text>{"W", Text::wide}, {"UTF8", Text::utf8}}) {
		const std::string letter(suffix);
		// DnsWriteQuestionToBuffer(buffer, size, name, type, id, recursion)
		registry.add("DnsWriteQuestionToBuffer_" + letter, 6, [text](ApiCall &call) {
			if (!call[1] || !call[2]) {
				call.fail(error_invalid_parameter);
				return;
			}
			const auto message = dns::question(read_name(call, call[2], text), uint16_t(call.u32(3)), uint16_t(call.u32(4)), call.u32(5) != 0);
			if (message.empty()) {
				call.fail(error_invalid_name);
				return;
			}
			const uint32_t capacity = call.load<uint32_t>(call[1]);
			call.store<uint32_t>(call[1], uint32_t(message.size()));
			if (!call[0] || capacity < message.size()) {
				call.fail(error_insufficient_buffer);
				return;
			}
			call.write(call[0], message);
			call.ret(1);
		});
		// The program has put the counts of the header in the processor's order before.
		registry.add("DnsExtractRecordsFromMessage_" + letter, 3, [&allocator, text](ApiCall &call) {
			constexpr size_t header = 12;
			if (!call[0] || !call[2] || (call.u32(1) & 0xffff) < header) {
				call.ret(call[0] && call[2] ? bad_packet : error_invalid_parameter);
				return;
			}
			auto bytes = call.read(call[0], call.u32(1) & 0xffff);
			for (const size_t at : {0, 4, 6, 8, 10})
				std::swap(bytes[at], bytes[at + 1]);
			const auto message = dns::parse(bytes);
			uint64_t list = 0;
			const uint32_t status = !message ? bad_packet : message->records.empty() ? no_records : give_records(call, allocator, message->records, text, list);
			call.store_pointer(call[2], list);
			call.ret(status);
		});
	}
}

// A service somebody offers, as DNS_SERVICE_INSTANCE: a block that has what its pointers name behind the structure.
struct ServiceInstance {
	std::u16string name;
	std::optional<std::u16string> host;
	std::vector<uint8_t> version4, version6;
	uint16_t port = 0, priority = 0, weight = 0;
	std::vector<std::pair<std::u16string, std::optional<std::u16string>>> properties;
	uint32_t interface_index = 0;
};

uint64_t place_instance(ApiCall &call, GuestAllocator &allocator, const ServiceInstance &instance)
{
	const size_t width = call.pointer_width(), numbers = 4 * width, count_at = numbers + 8, lists = (count_at + 4 + width - 1) / width * width;
	const size_t header = lists + 2 * width + 8, listed = instance.properties.size() * width;
	const auto length = [](const std::optional<std::u16string> &text) { return text ? (text->size() + 1) * 2 : 0; };
	size_t size = header + 2 * listed + instance.version4.size() + instance.version6.size() + length(instance.name) + length(instance.host);
	for (const auto &[key, value] : instance.properties)
		size += length(key) + length(value);
	const uint64_t block = allocator.allocate(size, true);
	if (!block)
		return 0;
	uint64_t next = block + header + 2 * listed;
	const auto put_bytes = [&](uint64_t field, const std::vector<uint8_t> &bytes) {
		if (bytes.empty())
			return;
		call.write(next, bytes);
		call.store_pointer(field, next);
		next += bytes.size();
	};
	const auto put_text = [&](uint64_t field, const std::optional<std::u16string> &text) {
		if (!text)
			return;
		call.put_wide(next, *text, text->size() + 1);
		call.store_pointer(field, next);
		next += length(text);
	};
	put_bytes(block + 2 * width, instance.version4);
	put_bytes(block + 3 * width, instance.version6);
	put_text(block, instance.name);
	put_text(block + width, instance.host);
	call.store(block + numbers, instance.port);
	call.store(block + numbers + 2, instance.priority);
	call.store(block + numbers + 4, instance.weight);
	call.store(block + count_at, uint32_t(instance.properties.size()));
	const uint64_t keys = block + header, values = keys + listed;
	if (listed) {
		call.store_pointer(block + lists, keys);
		call.store_pointer(block + lists + width, values);
	}
	for (size_t at = 0; at < instance.properties.size(); ++at) {
		put_text(keys + at * width, instance.properties[at].first);
		put_text(values + at * width, instance.properties[at].second);
	}
	call.store(block + lists + 2 * width, instance.interface_index);
	return block;
}

// The names and values of a service are two lists of pointers; a value may be missing.
void read_properties(ApiCall &call, ServiceInstance &instance, uint32_t count, uint64_t keys, uint64_t values)
{
	const size_t width = call.pointer_width();
	for (uint32_t at = 0; keys && at < count; ++at) {
		const uint64_t key = call.load_pointer(keys + at * width), value = values ? call.load_pointer(values + at * width) : 0;
		instance.properties.emplace_back(key ? call.wide(key) : std::u16string(), value ? std::optional(call.wide(value)) : std::nullopt);
	}
}

void register_instances(ApiRegistry &registry, GuestAllocator &allocator)
{
	registry.add("DnsServiceConstructInstance", 10, [&allocator](ApiCall &call) {
		if (!call[0] || !call[1]) {
			call.fail(error_invalid_parameter);
			return;
		}
		ServiceInstance instance{call.wide(call[0]), call.wide(call[1])};
		if (call[2])
			instance.version4 = call.read(call[2], 4);
		if (call[3])
			instance.version6 = call.read(call[3], 16);
		instance.port = uint16_t(call[4]);
		instance.priority = uint16_t(call[5]);
		instance.weight = uint16_t(call[6]);
		read_properties(call, instance, call.u32(7), call[8], call[9]);
		const uint64_t made = place_instance(call, allocator, instance);
		made ? call.ret(made) : call.fail(error_out_of_memory);
	});
	registry.add("DnsServiceCopyInstance", 1, [&allocator](ApiCall &call) {
		if (!call[0]) {
			call.fail(error_invalid_parameter);
			return;
		}
		const size_t width = call.pointer_width(), numbers = 4 * width, lists = (numbers + 12 + width - 1) / width * width;
		const auto pointer = [&](size_t offset) { return call.load_pointer(call[0] + offset); };
		ServiceInstance instance;
		if (const auto name = pointer(0))
			instance.name = call.wide(name);
		if (const auto host = pointer(width))
			instance.host = call.wide(host);
		if (const auto address = pointer(2 * width))
			instance.version4 = call.read(address, 4);
		if (const auto address = pointer(3 * width))
			instance.version6 = call.read(address, 16);
		instance.port = call.load<uint16_t>(call[0] + numbers);
		instance.priority = call.load<uint16_t>(call[0] + numbers + 2);
		instance.weight = call.load<uint16_t>(call[0] + numbers + 4);
		read_properties(call, instance, call.load<uint32_t>(call[0] + numbers + 8), pointer(lists), pointer(lists + width));
		instance.interface_index = call.load<uint32_t>(call[0] + lists + 2 * width);
		const uint64_t made = place_instance(call, allocator, instance);
		made ? call.ret(made) : call.fail(error_out_of_memory);
	});
	registry.add("DnsServiceFreeInstance", 1, [&allocator](ApiCall &call) {
		if (call[0])
			allocator.release(call[0]);
	});
}

void register_names(ApiRegistry &registry)
{
	for (const auto &[suffix, text] : {std::pair<const char *, Text>{"W", Text::wide}, {"A", Text::ansi}, {"UTF8", Text::utf8}}) {
		const std::string letter(suffix);
		registry.add("DnsValidateName_" + letter, 2, [text](ApiCall &call) { call.ret(validate_name(read_name(call, call[0], text), call.u32(1))); });
		if (text != Text::utf8)
			registry.add("DnsNameCompare_" + letter, 2, [text](ApiCall &call) {
				call.ret(call[0] && call[1] ? same_name(read_name(call, call[0], text), read_name(call, call[1], text)) : call[0] == call[1]);
			});
	}
}

}

void register_dns_api(ApiRegistry &registry, KernelContext &context)
{
	register_instances(registry, context.allocator);
	register_queries(registry, context.allocator);
	register_records(registry, context.allocator);
	register_messages(registry, context.allocator);
	register_names(registry);
}

}
