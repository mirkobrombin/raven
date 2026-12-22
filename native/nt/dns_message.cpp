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
