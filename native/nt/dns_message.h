#pragma once

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <vector>

// Messages of the domain name system (RFC 1035) as their records.

namespace raven {

namespace dns {

constexpr uint16_t type_a = 1, type_ns = 2, type_cname = 5, type_soa = 6, type_ptr = 12, type_mx = 15, type_txt = 16, type_aaaa = 28, type_srv = 33, type_dname = 39;

struct Record {
	std::string name;
	uint16_t type = 0;
	// 1 for an answer, 2 for an authority, 3 for what is added.
	uint8_t section = 0;
	uint32_t ttl = 0;
	// The names and texts the data holds, then its numbers, both in their order; data of other types is left as it is.
	std::vector<std::string> texts;
	std::vector<uint32_t> numbers;
	std::vector<uint8_t> data;
};

// Whether the names of a record's data are written out in it.
bool holds_names(uint16_t type);

struct Message {
	uint16_t id = 0, flags = 0;
	std::vector<Record> records;
	uint8_t code() const { return flags & 15; }
};

// None for a message that is cut short or points outside itself.
std::optional<Message> parse(std::span<const uint8_t> bytes);
// A name as labels with their lengths; empty for one no message can hold.
std::vector<uint8_t> encode_name(const std::string &name);
// A message with one question.
std::vector<uint8_t> question(const std::string &name, uint16_t type, uint16_t id, bool recursion);

// Asks the host's name servers and waits for them; the status is a DNS_STATUS, 0 when there are records of the type.
struct Answer {
	uint32_t status = 0;
	Message message;
};
Answer query(const std::string &name, uint16_t type);

}

}
