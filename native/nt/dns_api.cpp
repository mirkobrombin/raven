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
