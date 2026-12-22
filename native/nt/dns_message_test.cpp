#include "dns_message.h"

#include <iostream>
#include <stdexcept>

using namespace raven;

static void check(bool condition, const char *message)
{
	if (!condition)
		throw std::runtime_error(message);
}

static void append(std::vector<uint8_t> &bytes, std::initializer_list<int> more)
{
	for (const int value : more)
		bytes.push_back(uint8_t(value));
}

int main()
{
	try {
		auto bytes = dns::question("www.example.org", dns::type_a, 0x1234, true);
		check(bytes.size() == 12 + 17 + 4 && bytes[2] == 1 && bytes[12] == 3, "the question is not laid out as it should be");
		check(dns::question("a..b", 1, 0, false).empty() && dns::question(std::string(64, 'a'), 1, 0, false).empty(), "a name no message holds was taken");
		// An alias that points back at the name asked for, an address of it, a mail server and a text of two parts.
		bytes[2] = 0x81, bytes[3] = 0x80, bytes[7] = 4, bytes[11] = 1;
		append(bytes, {0xc0, 12, 0, 5, 0, 1, 0, 0, 1, 0, 0, 6, 3, 'w', 'e', 'b', 0xc0, 16});
		append(bytes, {3, 'w', 'e', 'b', 0xc0, 16, 0, 1, 0, 1, 0, 0, 0, 60, 0, 4, 192, 0, 2, 1});
		append(bytes, {0xc0, 16, 0, 15, 0, 1, 0, 0, 0, 60, 0, 9, 0, 10, 4, 'm', 'a', 'i', 'l', 0xc0, 16});
		append(bytes, {0xc0, 16, 0, 16, 0, 1, 0, 0, 0, 60, 0, 6, 2, 'h', 'i', 2, 'y', 'o'});
		append(bytes, {0xc0, 16, 0, 99, 0, 1, 0, 0, 0, 60, 0, 2, 7, 8});
		const auto message = dns::parse(bytes);
		check(message && message->id == 0x1234 && !message->code() && message->records.size() == 5, "the records were not all read");
		const auto &records = message->records;
		check(records[0].name == "www.example.org" && records[0].texts.at(0) == "web.example.org" && records[0].ttl == 256, "the alias is not right");
		check(records[1].name == "web.example.org" && records[1].data == std::vector<uint8_t>{192, 0, 2, 1}, "the address is not right");
		check(records[2].numbers.at(0) == 10 && records[2].texts.at(0) == "mail.example.org", "the mail server is not right");
		check(records[3].texts == std::vector<std::string>{"hi", "yo"} && records[4].section == 3 && records[4].data.size() == 2, "the text is not right");
		// Whatever is cut off or changed is refused or read, never followed out of the message or in circles.
		for (size_t size = 0; size < bytes.size(); ++size)
			check(!dns::parse(std::span(bytes).first(size)), "a message cut short was taken");
		for (size_t at = 0; at < bytes.size(); ++at)
			for (const int value : {0, 0x3f, 0xc0, 0xff}) {
				auto damaged = bytes;
				damaged[at] = uint8_t(value);
				(void)dns::parse(damaged);
			}
	} catch (const std::exception &error) {
		std::cerr << error.what() << '\n';
		return 1;
	}
	return 0;
}
