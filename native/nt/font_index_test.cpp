#include "font_index.h"

#include <chrono>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <thread>

static void check(bool value, const char *message)
{
	if (!value)
		throw std::runtime_error(message);
}

int main()
{
	std::filesystem::path folder;
	try {
		auto pattern = (std::filesystem::temp_directory_path() / "raven-font-index-XXXXXX").string();
		check(::mkdtemp(pattern.data()), "cannot make a folder");
		folder = pattern;
		const auto fonts = folder / "fonts", font = fonts / "one.ttf", absent = folder / "absent", file = folder / "index";
		std::filesystem::create_directory(fonts);
		std::ofstream(font) << "first";
		const std::vector<uint8_t> facts{1, 2, 3, 0, 255};
		const auto save = [&] {
			raven::FontIndex index;
			for (const auto &place : {fonts, font, absent})
				index.saw(place);
			index.save(file, "roots", facts);
		};
		save();
		check(!raven::FontIndex::load(file, "roots"), "places that changed a moment ago were trusted");
		const auto settle = [] { std::this_thread::sleep_for(std::chrono::milliseconds(2100)); };
		settle();
		save();
		check(raven::FontIndex::load(file, "roots") == facts, "the facts are not kept");
		check(!raven::FontIndex::load(file, "other roots"), "facts about other folders were given");
		// A font of the same size in the place of the first.
		std::ofstream(font) << "other";
		check(!raven::FontIndex::load(file, "roots"), "a changed font went unseen");
		settle();
		save();
		std::ofstream(fonts / "two.ttf") << "second";
		check(!raven::FontIndex::load(file, "roots"), "a new font went unseen");
		settle();
		save();
		std::filesystem::create_directory(absent);
		check(!raven::FontIndex::load(file, "roots"), "a folder made since went unseen");
		std::filesystem::remove(absent);
		std::filesystem::resize_file(file, std::filesystem::file_size(file) - 1);
		check(!raven::FontIndex::load(file, "roots"), "a cut index was read");
	} catch (const std::exception &error) {
		std::cerr << error.what() << '\n';
		if (!folder.empty())
			std::filesystem::remove_all(folder);
		return 1;
	}
	std::filesystem::remove_all(folder);
	return 0;
}
