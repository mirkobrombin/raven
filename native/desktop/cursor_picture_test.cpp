#include "cursor_picture.h"

#include <cstdio>
#include <initializer_list>
#include <stdexcept>
#include <string>
#include <string_view>

using namespace raven;

static void check(bool condition, const char *what)
{
	if (!condition)
		throw std::runtime_error(what);
}

static void put(std::vector<uint8_t> &bytes, uint32_t value, size_t size)
{
	for (size_t index = 0; index < size; ++index)
		bytes.push_back(uint8_t(value >> (index * 8)));
}

// A cursor file whose pictures are single bytes, which name their size.
static std::vector<uint8_t> cursor_file(std::initializer_list<uint8_t> sizes)
{
	std::vector<uint8_t> file;
	put(file, 0, 2);
	put(file, 2, 2);
	put(file, uint32_t(sizes.size()), 2);
	uint32_t at = 6 + uint32_t(sizes.size()) * 16;
	for (const auto size : sizes) {
		put(file, size, 1);
		put(file, size, 1);
		put(file, 0, 2);
		put(file, size / 4U, 2);
		put(file, size / 8U, 2);
		put(file, 1, 4);
		put(file, at++, 4);
	}
	file.insert(file.end(), sizes);
	return file;
}

static std::vector<uint8_t> chunk(std::string_view name, const std::vector<uint8_t> &contents)
{
	std::vector<uint8_t> bytes(name.begin(), name.end());
	put(bytes, uint32_t(contents.size()), 4);
	bytes.insert(bytes.end(), contents.begin(), contents.end());
	if (contents.size() & 1)
		bytes.push_back(0);
	return bytes;
}

static void add(std::vector<uint8_t> &to, const std::vector<uint8_t> &more) { to.insert(to.end(), more.begin(), more.end()); }

static std::vector<uint8_t> words(std::initializer_list<uint32_t> values)
{
	std::vector<uint8_t> bytes;
	for (const auto value : values)
		put(bytes, value, 4);
	return bytes;
}

static void pixels()
{
	// Three pixels in a row: one inverts, one is empty, one is red.
	IconBitmap image{{3, 1, {255, 255, 255, 0, 0, 0, 0, 0, 255, 0, 0, 255}}, {1, 1, 0}, {}, false};
	const auto frame = cursor_frame(image, 9, 0);
	check(frame.hotspot_x == 2 && frame.hotspot_y == 0, "the hot spot lies outside the picture");
	check(frame.pixels == std::vector<uint8_t>{0, 0, 0, 255, 255, 255, 255, 255, 0, 0, 255, 255}, "pixels without alpha");
	image = {{1, 1, {200, 100, 0, 128}}, {0}, {}, true};
	check(cursor_frame(image, 0, 0).pixels == std::vector<uint8_t>{0, 50, 100, 128}, "pixels with alpha");
}

static void files()
{
	const auto file = cursor_file({16, 32, 48});
	const auto large = cursor_in_file(file, 40, 48), first = cursor_in_file(file, 0, 0);
	check(large.cursor && large.bytes[0] == 48 && large.hotspot_x == 12 && large.hotspot_y == 6, "the picture nearest to a size");
	check(first.bytes[0] == 16, "the first picture");
	auto broken = file;
	broken.resize(broken.size() - 1);
	try {
		cursor_in_file(broken, 48, 48);
		check(false, "a truncated file was read");
	} catch (const std::runtime_error &error) {
		check(std::string_view(error.what()).starts_with("truncated"), error.what());
	}
}

static void animation()
{
	std::vector<uint8_t> frames{'f', 'r', 'a', 'm'}, body{'A', 'C', 'O', 'N'};
	add(frames, chunk("icon", cursor_file({16})));
	add(frames, chunk("icon", cursor_file({32})));
	add(body, chunk("anih", words({36, 2, 3, 0, 0, 0, 0, 6, 1})));
	add(body, chunk("rate", words({6, 60, 0})));
	add(body, chunk("seq ", words({1, 0, 1})));
	add(body, chunk("LIST", frames));
	const auto file = chunk("RIFF", body);
	const auto cursor = decode_animated_cursor(file);
	check(cursor && cursor->pictures.size() == 2 && cursor->steps.size() == 3, "pictures and steps");
	check(cursor->steps[0].picture == 1 && cursor->steps[0].milliseconds == 100 && cursor->steps[1].milliseconds == 1000, "the order and the lengths");
	check(cursor->steps[2].milliseconds == 10, "a step without a length");
	check(cursor_in_file(cursor->pictures[0], 0, 0).bytes[0] == 16, "a picture is a cursor file");
	check(!decode_animated_cursor(cursor_file({16})), "a still cursor is no animated one");
}

int main()
{
	try {
		pixels();
		files();
		animation();
	} catch (const std::exception &error) {
		std::fprintf(stderr, "%s\n", error.what());
		return 1;
	}
	std::puts("cursor pictures, files and animations are read");
}
