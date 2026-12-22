#include "dns_message.h"

#include <algorithm>
#include <cstring>

#include <arpa/nameser.h>
#include <netdb.h>
#include <netinet/in.h>
#include <resolv.h>

namespace raven::dns {

namespace {

class Reader {
public:
	explicit Reader(std::span<const uint8_t> bytes) : bytes(bytes) {}
	size_t at = 0;
	bool good = true;

	bool has(size_t count)
	{
		good = good && count <= bytes.size() && at <= bytes.size() - count;
		return good;
	}
	uint32_t number(size_t size)
	{
		uint32_t value = 0;
		if (has(size))
			for (size_t index = 0; index < size; ++index)
				value = value << 8 | bytes[at++];
		return value;
	}
	std::string text(size_t size)
	{
		if (!has(size))
			return {};
		std::string value(bytes.begin() + ptrdiff_t(at), bytes.begin() + ptrdiff_t(at + size));
		at += size;
		return value;
	}
	// Labels up to an empty one or a pointer to the rest elsewhere; a chain of pointers longer than any name is a loop.
	std::string name()
	{
		std::string value;
		size_t back = 0;
		for (int jumps = 0; jumps < 128 && value.size() < 256;) {
			const uint32_t length = number(1);
			if (!good || !length) {
				at = back ? back : at;
				return value;
			}
			if (length >= 0xc0) {
				const size_t target = (length & 0x3f) << 8 | number(1);
				back = back ? back : at;
				at = target;
				++jumps;
			} else if (length < 64) {
				value += (value.empty() ? "" : ".") + text(length);
			} else {
				break;
			}
		}
		good = false;
		return {};
	}

private:
	const std::span<const uint8_t> bytes;
};

void read_data(Reader &reader, Record &record, size_t size)
{
	const size_t end = reader.at + size;
	const auto numbers = [&](std::initializer_list<size_t> sizes) {
		for (const size_t each : sizes)
			record.numbers.push_back(reader.number(each));
	};
	switch (record.type) {
	case type_ns:
	case type_cname:
	case type_ptr:
	case type_dname:
		record.texts.push_back(reader.name());
		break;
	case type_mx:
		numbers({2});
		record.texts.push_back(reader.name());
		break;
	case type_srv:
		numbers({2, 2, 2});
		record.texts.push_back(reader.name());
		break;
	case type_soa:
		record.texts.push_back(reader.name());
		record.texts.push_back(reader.name());
		numbers({4, 4, 4, 4, 4});
		break;
	case type_txt:
		while (reader.good && reader.at < end)
			record.texts.push_back(reader.text(reader.number(1)));
		break;
	default: {
		const auto text = reader.text(size);
		record.data.assign(text.begin(), text.end());
	}
	}
	reader.good = reader.good && reader.at == end;
}

}

bool holds_names(uint16_t type)
{
	return type == type_ns || type == type_cname || type == type_ptr || type == type_dname || type == type_mx || type == type_srv || type == type_soa || type == type_txt;
}

std::optional<Message> parse(std::span<const uint8_t> bytes)
{
	Reader reader(bytes);
	Message message;
	message.id = uint16_t(reader.number(2));
	message.flags = uint16_t(reader.number(2));
	const uint32_t questions = reader.number(2);
	uint32_t counts[3] = {};
	for (auto &count : counts)
		count = reader.number(2);
	for (uint32_t index = 0; reader.good && index < questions; ++index) {
		reader.name();
		reader.number(4);
	}
	for (uint8_t section = 1; section <= 3; ++section)
		for (uint32_t index = 0; reader.good && index < counts[section - 1]; ++index) {
			Record record;
			record.section = section;
			record.name = reader.name();
			record.type = uint16_t(reader.number(2));
			reader.number(2);
			record.ttl = reader.number(4);
			const size_t size = reader.number(2);
			if (reader.has(size))
				read_data(reader, record, size);
			message.records.push_back(std::move(record));
		}
	return reader.good ? std::optional(std::move(message)) : std::nullopt;
}

std::vector<uint8_t> encode_name(const std::string &name)
{
	std::vector<uint8_t> bytes;
	const size_t end = name.ends_with('.') ? name.size() - 1 : name.size();
	for (size_t at = 0; at < end;) {
		const size_t length = std::min(name.find('.', at), end) - at;
		if (!length || length > 63)
			return {};
		bytes.push_back(uint8_t(length));
		bytes.insert(bytes.end(), name.begin() + ptrdiff_t(at), name.begin() + ptrdiff_t(at + length));
		at += length + 1;
	}
	bytes.push_back(0);
	return bytes.size() > 255 ? std::vector<uint8_t>() : bytes;
}

std::vector<uint8_t> question(const std::string &name, uint16_t type, uint16_t id, bool recursion)
{
	const auto encoded = encode_name(name);
	if (encoded.empty())
		return {};
	std::vector<uint8_t> bytes = {uint8_t(id >> 8), uint8_t(id), uint8_t(recursion ? 1 : 0), 0, 0, 1, 0, 0, 0, 0, 0, 0};
	bytes.insert(bytes.end(), encoded.begin(), encoded.end());
	bytes.insert(bytes.end(), {uint8_t(type >> 8), uint8_t(type), 0, 1});
	return bytes;
}

Answer query(const std::string &name, uint16_t type)
{
	constexpr uint32_t format_error = 9001, server_failure = 9002, name_error = 9003, no_records = 9501, bad_packet = 9502, no_servers = 9852, timed_out = 1460;
	struct __res_state state {};
	if (::res_ninit(&state))
		return {no_servers, {}};
	std::vector<uint8_t> bytes(65535);
	const int size = ::res_nquery(&state, name.c_str(), ns_c_in, type, bytes.data(), int(bytes.size()));
	const int error = state.res_h_errno;
	::res_nclose(&state);
	if (size < 0)
		return {error == HOST_NOT_FOUND ? name_error : error == NO_DATA ? no_records : error == NO_RECOVERY ? format_error : error == TRY_AGAIN ? timed_out : server_failure, {}};
	auto message = parse(std::span(bytes).first(std::min(size_t(size), bytes.size())));
	return message ? Answer{0, std::move(*message)} : Answer{bad_packet, {}};
}

}
