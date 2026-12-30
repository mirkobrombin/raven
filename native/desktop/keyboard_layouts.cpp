#include "keyboard.h"

namespace raven {

namespace {

struct Named {
	std::string_view name;
	KeyboardLayout layout;
};

constexpr KeyboardLayout of(uint16_t language, uint8_t charset)
{
	return {uint32_t(language) << 16 | language, language, charset};
}

// The layouts of the X keyboard database by the start of their names, the narrower name first, with the Windows layout of the same
// language and country. A layout whose number is not its language's own carries both.
constexpr Named known[] = {
	{"English (US, intl.", {0xf0010409, 0x00020409, 0}}, {"English (Dvorak", {0xf0020409, 0x00010409, 0}}, {"English (UK", of(0x0809, 0)},
	{"English (Canada", of(0x1009, 0)}, {"English (Australian", {0x04090c09, 0x00000409, 0}}, {"English (South Africa", {0x04091c09, 0x00000409, 0}},
	{"English (India", {0x40094009, 0x00004009, 0}}, {"English", of(0x0409, 0)}, {"Italian", of(0x0410, 0)},
	{"German (Switzerland", of(0x0807, 0)}, {"German (Austria", {0x04070c07, 0x00000407, 0}}, {"German", of(0x0407, 0)},
	{"French (Canada", {0x10090c0c, 0x00001009, 0}}, {"French (Switzerland", of(0x100c, 0)}, {"French", of(0x040c, 0)}, {"Belgian", of(0x080c, 0)},
	{"Spanish (Latin American", of(0x080a, 0)}, {"Spanish", {0x040a0c0a, 0x0000040a, 0}}, {"Portuguese (Brazil", of(0x0416, 0)},
	{"Portuguese", of(0x0816, 0)}, {"Dutch", of(0x0413, 0)}, {"Danish", of(0x0406, 0)}, {"Norwegian", of(0x0414, 0)}, {"Swedish", of(0x041d, 0)},
	{"Finnish", of(0x040b, 0)}, {"Icelandic", of(0x040f, 0)}, {"Irish", of(0x1809, 0)}, {"Polish", {0x04150415, 0x00000415, 238}},
	{"Czech", of(0x0405, 238)}, {"Slovak", of(0x041b, 238)}, {"Hungarian", of(0x040e, 238)}, {"Romanian", of(0x0418, 238)},
	{"Croatian", of(0x041a, 238)}, {"Slovenian", of(0x0424, 238)}, {"Bosnian", {0x041a141a, 0x0000041a, 238}}, {"Serbian (Latin", of(0x081a, 238)},
	{"Serbian", of(0x0c1a, 204)}, {"Macedonian", of(0x042f, 204)}, {"Bulgarian", of(0x0402, 204)}, {"Russian", of(0x0419, 204)},
	{"Ukrainian", of(0x0422, 204)}, {"Belarusian", of(0x0423, 204)}, {"Greek", of(0x0408, 161)}, {"Turkish", of(0x041f, 162)},
	{"Hebrew", of(0x040d, 177)}, {"Arabic", of(0x0401, 178)}, {"Persian", of(0x0429, 178)}, {"Estonian", of(0x0425, 186)},
	{"Latvian", of(0x0426, 186)}, {"Lithuanian", of(0x0427, 186)}, {"Vietnamese", of(0x042a, 163)}, {"Thai", of(0x041e, 222)},
	{"Japanese", of(0x0411, 128)}, {"Korean", of(0x0412, 129)}, {"Chinese", of(0x0804, 134)},
};

}

KeyboardLayout windows_keyboard_layout(std::string_view name)
{
	for (const auto &entry : known)
		if (name.starts_with(entry.name))
			return entry.layout;
	return {};
}

}
